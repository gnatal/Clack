#!/usr/bin/env python3
"""Issue lookups for GitHub Issues, Jira and Linear.

    /issue owner/repo#12     GitHub, for repositories in GITHUB_REPOS
    /issue OPS-12            Jira, for projects in JIRA_PROJECTS; Linear, for teams in LINEAR_TEAMS

With the 'Read messages' permission it also unfurls references people post in channels
that are not end-to-end encrypted. Everyone in the channel sees what is unfurled, so list
only repositories and projects that all of them may read.
"""

import base64
import json
import os
import re
import urllib.error
import urllib.parse
import urllib.request

from clack_bot import Bot
from clack_cards import card

GITHUB_REF = re.compile(
    r"(?<![\w./-])(?:https://github\.com/)?([A-Za-z0-9-]{1,39}/[A-Za-z0-9._-]{1,100})(?:#|/(?:issues|pull)/)(\d{1,9})\b")
KEY_REF = re.compile(r"(?<![A-Za-z0-9-])([A-Z][A-Z0-9]{1,9})-(\d{1,7})(?![\w-])")
MAX_UNFURLS = 3
MAX_RESPONSE_BYTES = 1024 * 1024
LINEAR_QUERY = """query($id: String!) { issue(id: $id) {
  identifier title url description priorityLabel state { name type } assignee { displayName } } }"""


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None


def fetch_json(url, headers, body=None):
    data = None if body is None else json.dumps(body).encode("utf-8")
    base = {"Accept": "application/json", "User-Agent": "clack-issue-bot"}
    if data is not None:
        base["Content-Type"] = "application/json"
    request = urllib.request.Request(url, data=data, headers={**base, **headers})
    with urllib.request.build_opener(_NoRedirect).open(request, timeout=8) as response:
        raw = response.read(MAX_RESPONSE_BYTES + 1)
    if len(raw) > MAX_RESPONSE_BYTES:
        raise ValueError("response too large")
    return json.loads(raw)


def _names(text):
    return {name.strip() for name in (text or "").split(",") if name.strip()}


class Trackers:
    def __init__(self, env, fetch=fetch_json):
        self._fetch = fetch
        self.github_repos = {name.lower() for name in _names(env.get("GITHUB_REPOS"))}
        self._github_token = env.get("GITHUB_TOKEN", "")
        self.jira_projects = _names(env.get("JIRA_PROJECTS"))
        self._jira_url = env.get("JIRA_URL", "").rstrip("/")
        self._jira_login = f"{env.get('JIRA_EMAIL', '')}:{env.get('JIRA_API_TOKEN', '')}"
        self.linear_teams = _names(env.get("LINEAR_TEAMS"))
        self._linear_key = env.get("LINEAR_API_KEY", "")
        if self.jira_projects and not self._jira_url.startswith("https://"):
            raise SystemExit("JIRA_URL must start with https://")

    def references(self, text):
        """[(tracker, name, number)] in `text` that this bot may look up, without repeats."""
        found = [("github", repo, number) for repo, number in GITHUB_REF.findall(text)
                 if repo.lower() in self.github_repos]
        for project, number in KEY_REF.findall(text):
            if project in self.jira_projects:
                found.append(("jira", project, number))
            elif project in self.linear_teams:
                found.append(("linear", project, number))
        return list(dict.fromkeys(found))

    def look_up(self, reference):
        tracker, name, number = reference
        return {"github": self._github, "jira": self._jira, "linear": self._linear}[tracker](name, number)

    def _github(self, repo, number):
        headers = {"Accept": "application/vnd.github+json"}
        if self._github_token:
            headers["Authorization"] = "Bearer " + self._github_token
        return github_card(repo, self._fetch(f"https://api.github.com/repos/{repo}/issues/{number}", headers))

    def _jira(self, project, number):
        login = base64.b64encode(self._jira_login.encode("utf-8")).decode("ascii")
        fields = "summary,status,assignee,priority,issuetype"
        issue = self._fetch(f"{self._jira_url}/rest/api/2/issue/{project}-{number}?fields={fields}",
                            {"Authorization": "Basic " + login})
        return jira_card(self._jira_url, issue)

    def _linear(self, team, number):
        answer = self._fetch("https://api.linear.app/graphql", {"Authorization": self._linear_key},
                             {"query": LINEAR_QUERY, "variables": {"id": f"{team}-{number}"}})
        issue = (answer.get("data") or {}).get("issue")
        if issue is None:
            raise LookupError("not found")
        return linear_card(issue)


def github_card(repo, issue):
    is_pull = "pull_request" in issue
    is_merged = bool((issue.get("pull_request") or {}).get("merged_at"))
    state = "merged" if is_merged else issue.get("state", "")
    status = {"open": "info", "merged": "success"}.get(state, "neutral")
    people = ", ".join(a["login"] for a in issue.get("assignees") or [])
    return card(f"{repo}#{issue['number']}: {issue['title']}", (issue.get("body") or "")[:400], status=status,
                url=issue.get("html_url", ""),
                fields=[("Type", "Pull request" if is_pull else "Issue"), ("State", state), ("Assigned to", people),
                        ("Labels", ", ".join(label["name"] for label in issue.get("labels") or []))])


def jira_card(base_url, issue):
    fields = issue.get("fields") or {}
    state = fields.get("status") or {}
    category = (state.get("statusCategory") or {}).get("key", "")
    status = {"done": "success", "indeterminate": "info"}.get(category, "neutral")
    return card(f"{issue['key']}: {fields.get('summary', '')}", status=status,
                url=f"{base_url}/browse/{urllib.parse.quote(issue['key'])}",
                fields=[("Type", (fields.get("issuetype") or {}).get("name")), ("Status", state.get("name")),
                        ("Assigned to", (fields.get("assignee") or {}).get("displayName")),
                        ("Priority", (fields.get("priority") or {}).get("name"))])


def linear_card(issue):
    state = issue.get("state") or {}
    status = {"completed": "success", "started": "info"}.get(state.get("type"), "neutral")
    return card(f"{issue['identifier']}: {issue['title']}", (issue.get("description") or "")[:400], status=status,
                url=issue.get("url", ""),
                fields=[("Status", state.get("name")),
                        ("Assigned to", (issue.get("assignee") or {}).get("displayName")),
                        ("Priority", issue.get("priorityLabel"))])


def install(bot, trackers, is_unfurling):
    def find(reference):
        try:
            return trackers.look_up(reference), ""
        except (urllib.error.URLError, OSError, ValueError, LookupError, KeyError, TypeError) as error:
            code = getattr(error, "code", None)
            return None, "It does not exist, or this bot may not see it." if code in (401, 403, 404) \
                or isinstance(error, LookupError) else "The issue tracker did not answer properly."

    @bot.command("issue", usage="owner/repo#12 | OPS-12", description="Show an issue in this channel")
    def issue(event):
        references = trackers.references(event.value)
        if not references:
            event.reply("Nothing I can look up there. Use owner/repo#12 or a key like OPS-12.")
            return
        found, problem = find(references[0])
        if found is None:
            event.reply(problem)
        else:
            event.announce(found["title"], found)

    if is_unfurling:
        @bot.on_message
        def unfurl(message):
            for reference in trackers.references(message.text)[:MAX_UNFURLS]:
                found, _ = find(reference)
                if found is not None:
                    bot.send(message.channel_id, found["title"], found)


if __name__ == "__main__":
    main_bot = Bot.from_env()
    install(main_bot, Trackers(os.environ), os.environ.get("ISSUE_UNFURL", "0") == "1")
    main_bot.run()
