"""Build Clack cards and post them to an incoming webhook. Standard library only."""

import json
import urllib.parse
import urllib.request

MAX_TITLE = 160
MAX_TEXT = 2000
MAX_URL = 500
MAX_FIELDS = 10
MAX_FIELD_NAME = 60
MAX_FIELD_VALUE = 200
MAX_ACTIONS = 5
MAX_OPTIONS = 10
MAX_LABEL = 48
MAX_JSON = 6144
MAX_FALLBACK = 1000


def clip(value, limit, keep_lines=False):
    """Text cut to `limit` UTF-8 bytes, without control characters."""
    text = "" if value is None else str(value)
    text = "".join(c if c.isprintable() or (keep_lines and c == "\n") else " " for c in text)
    text = text.strip()
    raw = text.encode("utf-8", "ignore")
    if len(raw) <= limit:
        return raw.decode("utf-8")
    return raw[: limit - 3].decode("utf-8", "ignore").rstrip() + "\u2026"


def safe_url(value):
    """The URL if a card may link to it, otherwise ''."""
    url = value if isinstance(value, str) else ""
    is_plain = all(0x20 < ord(c) < 0x7F and c not in '"<>\\' for c in url)
    if is_plain and len(url) <= MAX_URL and url.startswith(("https://", "http://")):
        return url
    return ""


def button(action_id, label, value=""):
    return {"type": "button", "id": action_id, "label": clip(label, MAX_LABEL), "value": value}


def link(label, url):
    return {"type": "link", "label": clip(label, MAX_LABEL), "url": url}


def select(action_id, label, options):
    """`options` is a list of (label, value) pairs."""
    rows = [{"label": clip(name, MAX_LABEL), "value": value} for name, value in options[:MAX_OPTIONS]]
    return {"type": "select", "id": action_id, "label": clip(label, MAX_LABEL), "options": rows}


def card(title, text="", status="neutral", url="", fields=(), actions=()):
    """A card within the server's limits. `fields` is a list of (name, value) pairs."""
    out = {"status": status, "title": clip(title, MAX_TITLE)}
    if text:
        out["text"] = clip(text, MAX_TEXT, keep_lines=True)
    if safe_url(url):
        out["url"] = url
    rows = [{"name": clip(n, MAX_FIELD_NAME), "value": clip(v, MAX_FIELD_VALUE)} for n, v in fields]
    rows = [r for r in rows if r["name"] and r["value"]][:MAX_FIELDS]
    if rows:
        out["fields"] = rows
    if actions:
        out["actions"] = list(actions)[:MAX_ACTIONS]
    while len(json.dumps(out, ensure_ascii=False).encode("utf-8")) > MAX_JSON and out.get("text"):
        out["text"] = clip(out["text"], len(out["text"].encode("utf-8")) // 2, keep_lines=True)
    return out


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None


def post_webhook(url, text, card_json=None, timeout=10):
    """Post to a Clack incoming webhook. Raises urllib.error.URLError when it is refused."""
    if urllib.parse.urlsplit(url).scheme not in ("http", "https"):
        raise ValueError("the webhook URL must be http(s)")
    body = {"text": clip(text, MAX_FALLBACK, keep_lines=True)}
    if card_json is not None:
        body["card"] = card_json
    request = urllib.request.Request(
        url,
        data=json.dumps(body, ensure_ascii=False).encode("utf-8"),
        headers={"Content-Type": "application/json; charset=utf-8"},
        method="POST",
    )
    with urllib.request.build_opener(_NoRedirect).open(request, timeout=timeout) as response:
        return response.status
