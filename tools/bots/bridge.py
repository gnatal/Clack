#!/usr/bin/env python3
"""Turns other services' webhooks into Clack cards. Standard library only.

Listens on 127.0.0.1:9400 (BRIDGE_HOST, BRIDGE_PORT); put an HTTPS proxy in front.
A path works only when its secret is set, and every request is checked against it:

    /github       GITHUB_SECRET        signature
    /gitlab       GITLAB_SECRET        secret token header
    /linear       LINEAR_SECRET        signature
    /jira         JIRA_SECRET          signature
    /alertmanager ALERTMANAGER_SECRET  Authorization: Bearer <secret>
    /grafana      GRAFANA_SECRET       Authorization: Bearer <secret>
    /uptime-kuma  UPTIME_KUMA_SECRET   Authorization: Bearer <secret>

Cards go to CLACK_WEBHOOK_URL, or to <SOURCE>_WEBHOOK_URL (GITHUB_WEBHOOK_URL, ...) when set.
"""

import collections
import hashlib
import hmac
import http.server
import json
import logging
import os
import threading
import time
import urllib.error

from clack_cards import MAX_FIELDS, card, post_webhook

MAX_BODY_BYTES = 2 * 1024 * 1024
MAX_AGE_MS = 5 * 60 * 1000
MAX_REMEMBERED = 1024
MIN_SECRET_CHARS = 16

log = logging.getLogger("clack_bridge")


def _signed(secret, body, given):
    expected = hmac.new(secret.encode("utf-8"), body, hashlib.sha256).hexdigest()
    return hmac.compare_digest(expected.encode("ascii"), given.encode("utf-8", "replace"))


def _hub_signature(header):
    def check(secret, headers, body):
        given = headers.get(header, "")
        return given.startswith("sha256=") and _signed(secret, body, given[7:])
    return check


def _linear_signature(secret, headers, body):
    return _signed(secret, body, headers.get("Linear-Signature", ""))


def _shared_token(header, prefix=""):
    def check(secret, headers, body):
        given = headers.get(header, "").encode("utf-8", "replace")
        return hmac.compare_digest(given, (prefix + secret).encode("utf-8"))
    return check


def _person(value, *keys):
    return next((value[k] for k in keys if isinstance(value, dict) and value.get(k)), "")


def format_github(headers, data):
    event = headers.get("X-GitHub-Event", "")
    repo = _person(data.get("repository") or {}, "full_name")
    sender = _person(data.get("sender") or {}, "login")
    action = data.get("action", "")
    if event == "pull_request" and action in ("opened", "reopened", "closed", "ready_for_review"):
        pull = data["pull_request"]
        verb = "merged" if pull.get("merged") else action.replace("_", " ")
        status = {"merged": "success", "closed": "neutral"}.get(verb, "info")
        return card(f"PR #{pull['number']} {verb}: {pull['title']}", status=status, url=pull["html_url"],
                    fields=[("Repository", repo), ("By", sender),
                            ("Branch", f"{pull['head']['ref']} into {pull['base']['ref']}")])
    if event == "pull_request_review" and action == "submitted":
        review, pull = data["review"], data["pull_request"]
        state = review.get("state", "").lower()
        if state == "commented" and not review.get("body"):
            return None
        status = {"approved": "success", "changes_requested": "warning"}.get(state, "info")
        return card(f"PR #{pull['number']} review, {state.replace('_', ' ')}: {pull['title']}", review.get("body"),
                    status=status, url=review["html_url"], fields=[("Repository", repo), ("Reviewer", sender)])
    if event == "workflow_run" and action == "completed":
        run = data["workflow_run"]
        result = run.get("conclusion") or "unknown"
        status = {"success": "success", "failure": "danger", "timed_out": "danger"}.get(result, "neutral")
        return card(f"{run['name']}: {result.replace('_', ' ')}", status=status, url=run["html_url"],
                    fields=[("Repository", repo), ("Branch", run.get("head_branch")), ("By", sender),
                            ("Commit", str(run.get("head_sha", ""))[:10])])
    if event == "release" and action == "published":
        release = data["release"]
        return card(f"{repo} released {release.get('name') or release['tag_name']}", release.get("body"),
                    status="success", url=release["html_url"], fields=[("Tag", release["tag_name"]), ("By", sender)])
    if event == "issues" and action in ("opened", "reopened", "closed"):
        issue = data["issue"]
        return card(f"Issue #{issue['number']} {action}: {issue['title']}",
                    status="neutral" if action == "closed" else "info", url=issue["html_url"],
                    fields=[("Repository", repo), ("By", sender)])
    return None


def format_gitlab(headers, data):
    kind = data.get("object_kind", "")
    project = _person(data.get("project") or {}, "path_with_namespace", "name")
    who = _person(data.get("user") or {}, "name", "username")
    item = data.get("object_attributes") or {}
    verbs = {"open": "opened", "reopen": "reopened", "close": "closed", "merge": "merged", "approved": "approved",
             "unapproved": "approval withdrawn"}
    if kind in ("merge_request", "issue") and item.get("action") in verbs:
        verb = verbs[item["action"]]
        status = {"merged": "success", "approved": "success", "closed": "neutral",
                  "approval withdrawn": "warning"}.get(verb, "info")
        name = f"MR !{item['iid']}" if kind == "merge_request" else f"Issue #{item['iid']}"
        return card(f"{name} {verb}: {item['title']}", status=status, url=item.get("url", ""),
                    fields=[("Project", project), ("By", who)])
    if kind == "pipeline" and item.get("status") in ("success", "failed", "canceled"):
        status = {"success": "success", "failed": "danger"}.get(item["status"], "neutral")
        base = _person(data.get("project") or {}, "web_url")
        return card(f"Pipeline #{item['id']}: {item['status']}", status=status,
                    url=item.get("url") or f"{base}/-/pipelines/{item['id']}",
                    fields=[("Project", project), ("Branch", item.get("ref")), ("By", who)])
    if kind == "release" and data.get("action") == "create":
        return card(f"{project} released {data.get('name') or data.get('tag')}", data.get("description"),
                    status="success", url=data.get("url", ""), fields=[("Tag", data.get("tag"))])
    return None


def format_alerts(headers, data):
    alerts = [a for a in data.get("alerts") or [] if isinstance(a, dict)]
    if not alerts:
        return None
    is_firing = data.get("status") == "firing"
    labels = data.get("commonLabels") or {}
    notes = data.get("commonAnnotations") or {}
    is_warning = labels.get("severity") in ("warning", "info")
    status = ("warning" if is_warning else "danger") if is_firing else "success"
    name = labels.get("alertname") or data.get("title") or "Alerts"
    rows = []
    for alert in alerts[:MAX_FIELDS]:
        own, texts = alert.get("labels") or {}, alert.get("annotations") or {}
        rows.append((own.get("instance") or own.get("alertname") or "alert",
                     f"{alert.get('status', '')} {texts.get('summary') or texts.get('description') or ''}"))
    link = data.get("externalURL") or alerts[0].get("generatorURL") or ""
    return card(f"{'Firing' if is_firing else 'Resolved'}: {name} ({len(alerts)})",
                notes.get("summary") or notes.get("description") or "", status=status, url=link, fields=rows)


def format_uptime_kuma(headers, data):
    beat, monitor = data.get("heartbeat"), data.get("monitor")
    if not beat or not monitor:
        return card("Uptime Kuma", data.get("msg", ""), status="info")
    word, status = {0: ("down", "danger"), 1: ("up", "success"), 2: ("pending", "warning"),
                    3: ("in maintenance", "neutral")}.get(beat.get("status"), ("changed", "info"))
    return card(f"{monitor.get('name', 'Monitor')} is {word}", beat.get("msg"), status=status,
                url=monitor.get("url") or "", fields=[("When", beat.get("time"))])


def format_linear(headers, data):
    if data.get("type") != "Issue" or data.get("action") not in ("create", "update"):
        return None
    if data["action"] == "update" and not {"stateId", "assigneeId"} & set(data.get("updatedFrom") or {}):
        return None
    issue = data["data"]
    state = issue.get("state") or {}
    status = {"completed": "success", "started": "info"}.get(state.get("type"), "neutral")
    verb = "created" if data["action"] == "create" else "updated"
    return card(f"{issue['identifier']} {verb}: {issue['title']}", status=status,
                url=data.get("url") or issue.get("url") or "",
                fields=[("Status", state.get("name")), ("Assigned to", _person(issue.get("assignee") or {}, "name")),
                        ("By", _person(data.get("actor") or {}, "name"))])


def format_jira(headers, data):
    event = data.get("webhookEvent", "")
    if event not in ("jira:issue_created", "jira:issue_updated"):
        return None
    changes = {c.get("field"): c for c in (data.get("changelog") or {}).get("items") or []}
    if event == "jira:issue_updated" and not {"status", "assignee"} & set(changes):
        return None
    issue = data["issue"]
    fields = issue.get("fields") or {}
    state = fields.get("status") or {}
    category = (state.get("statusCategory") or {}).get("key", "")
    base = issue.get("self", "").split("/rest/", 1)[0]
    verb = "created" if event == "jira:issue_created" else "updated"
    return card(f"{issue['key']} {verb}: {fields.get('summary', '')}",
                status={"done": "success", "indeterminate": "info"}.get(category, "neutral"),
                url=f"{base}/browse/{issue['key']}" if base else "",
                fields=[("Status", state.get("name")),
                        ("Assigned to", _person(fields.get("assignee") or {}, "displayName")),
                        ("By", _person(data.get("user") or {}, "displayName"))])


Source = collections.namedtuple("Source", "check format delivery_header")
SOURCES = {
    "github": Source(_hub_signature("X-Hub-Signature-256"), format_github, "X-GitHub-Delivery"),
    "gitlab": Source(_shared_token("X-Gitlab-Token"), format_gitlab, "X-Gitlab-Event-UUID"),
    "linear": Source(_linear_signature, format_linear, "Linear-Delivery"),
    "jira": Source(_hub_signature("X-Hub-Signature"), format_jira, "X-Atlassian-Webhook-Identifier"),
    "alertmanager": Source(_shared_token("Authorization", "Bearer "), format_alerts, None),
    "grafana": Source(_shared_token("Authorization", "Bearer "), format_alerts, None),
    "uptime-kuma": Source(_shared_token("Authorization", "Bearer "), format_uptime_kuma, None),
}


class Bridge:
    def __init__(self, env, post=post_webhook, now_ms=lambda: int(time.time() * 1000)):
        self._post, self._now_ms = post, now_ms
        self._secrets, self._targets = {}, {}
        self._seen, self._lock = collections.OrderedDict(), threading.Lock()
        for name in SOURCES:
            prefix = name.upper().replace("-", "_")
            secret = env.get(prefix + "_SECRET", "")
            target = env.get(prefix + "_WEBHOOK_URL") or env.get("CLACK_WEBHOOK_URL", "")
            if not secret:
                continue
            if len(secret) < MIN_SECRET_CHARS:
                raise SystemExit(f"{prefix}_SECRET is too short: use at least {MIN_SECRET_CHARS} characters.")
            if not target:
                raise SystemExit(f"Set CLACK_WEBHOOK_URL or {prefix}_WEBHOOK_URL.")
            self._secrets[name], self._targets[name] = secret, target

    @property
    def enabled(self):
        return sorted(self._secrets)

    def _claim(self, key):
        with self._lock:
            if key in self._seen:
                return False
            self._seen[key] = True
            while len(self._seen) > MAX_REMEMBERED:
                self._seen.popitem(last=False)
            return True

    def _release(self, key):
        with self._lock:
            self._seen.pop(key, None)

    def handle(self, path, headers, body):
        """(HTTP status, text) for one request."""
        name = path.split("?", 1)[0].strip("/")
        if name not in self._secrets:
            return 404, "not found"
        source = SOURCES[name]
        if not source.check(self._secrets[name], headers, body):
            log.warning("%s: refused a request with a wrong signature or token", name)
            return 401, "bad signature"
        try:
            data = json.loads(body)
            if not isinstance(data, dict):
                raise ValueError("not an object")
            if name == "linear" and abs(self._now_ms() - int(data.get("webhookTimestamp", 0))) > MAX_AGE_MS:
                return 401, "too old"
            message = source.format(headers, data)
        except (ValueError, KeyError, TypeError, AttributeError, RecursionError):
            log.warning("%s: could not read a payload", name)
            return 400, "unexpected payload"
        if message is None:
            return 200, "ignored"
        return self._deliver(name, source, headers, message)

    def _deliver(self, name, source, headers, message):
        delivery = headers.get(source.delivery_header, "") if source.delivery_header else ""
        key = (name, delivery)
        if delivery and not self._claim(key):
            return 200, "already delivered"
        try:
            self._post(self._targets[name], message["title"], message)
        except (urllib.error.URLError, OSError) as error:
            if delivery:
                self._release(key)
            log.error("%s: Clack did not accept the card (%s)", name, getattr(error, "code", "no answer"))
            return 502, "clack did not accept it"
        return 200, "ok"


def make_handler(bridge):
    class Handler(http.server.BaseHTTPRequestHandler):
        timeout = 15
        server_version = "clack-bridge"
        sys_version = ""

        def do_POST(self):
            length = self.headers.get("Content-Length", "")
            if not (length.isascii() and length.isdigit()):
                self._answer(411, "length required")
            elif int(length) > MAX_BODY_BYTES:
                self._answer(413, "too large")
            else:
                self._answer(*bridge.handle(self.path, self.headers, self.rfile.read(int(length))))

        def _answer(self, code, text):
            raw = text.encode("ascii")
            self.close_connection = True
            self.send_response(code)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def log_message(self, *arguments):
            pass

    return Handler


def main():
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    bridge = Bridge(os.environ)
    if not bridge.enabled:
        raise SystemExit("Nothing to do: set at least one <SOURCE>_SECRET. See the top of bridge.py.")
    address = (os.environ.get("BRIDGE_HOST", "127.0.0.1"), int(os.environ.get("BRIDGE_PORT", "9400")))
    with http.server.ThreadingHTTPServer(address, make_handler(bridge)) as server:
        log.info("listening on %s:%d for %s", address[0], address[1], ", ".join(bridge.enabled))
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
