import datetime
import hashlib
import hmac
import http.client
import http.server
import json
import pathlib
import sys
import tempfile
import threading
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
sys.dont_write_bytecode = True

import bridge
import clack_cards
import issue_bot
import poll_bot
import standup_bot

SECRET = "0123456789abcdef-secret"


class FakeEvent:
    def __init__(self, value="", user=1, channel=10):
        self.value, self.user_id, self.user_name, self.channel_id = value, user, f"user{user}", channel
        self.replies, self.posts = [], []

    def reply(self, text):
        self.replies.append(text)

    def announce(self, text, card=None):
        self.posts.append((text, card))


class FakeBot:
    def __init__(self):
        self.commands, self.actions, self.messages, self.ticks, self.sent = {}, {}, [], [], []

    def command(self, name, usage="", description=""):
        return lambda f: self.commands.setdefault(name, f)

    def action(self, name):
        return lambda f: self.actions.setdefault(name, f)

    def on_message(self, handler):
        self.messages.append(handler)
        return handler

    def every(self, seconds):
        return lambda f: self.ticks.append(f) or f

    def channel_id(self, name):
        return 10 if name == "team" else None

    def send(self, channel_id, text, card=None):
        self.sent.append((channel_id, text, card))


class CardTests(unittest.TestCase):
    def test_limits_count_bytes_and_keep_whole_characters(self):
        self.assertLessEqual(len(clack_cards.clip("é" * 200, 160).encode("utf-8")), 160)
        built = clack_cards.card("t" * 500, "\u20ac" * 5000, fields=[("n" * 99, "\u20ac" * 999)] * 50)
        self.assertLessEqual(len(json.dumps(built, ensure_ascii=False).encode("utf-8")), clack_cards.MAX_JSON)
        self.assertEqual(len(built["fields"]), clack_cards.MAX_FIELDS)

    def test_control_characters_and_odd_urls_are_dropped(self):
        built = clack_cards.card("a\x00b\nc", url="javascript:alert(1)")
        self.assertEqual(built["title"], "a b c")
        self.assertNotIn("url", built)
        self.assertEqual(clack_cards.safe_url("https://a.example/<x>"), "")


class PollTests(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.path = pathlib.Path(self.folder.name) / "polls.json"
        self.bot = FakeBot()
        poll_bot.install(self.bot, poll_bot.Polls(self.path))

    def test_vote_change_results_and_restart(self):
        start = FakeEvent('"Lunch today?" Pizza Sushi')
        self.bot.commands["poll"](start)
        actions = start.posts[0][1]["actions"]
        self.assertEqual([a["label"] for a in actions], ["Pizza", "Sushi", "Post results"])
        for user, choice in ((1, 0), (2, 0), (1, 1)):
            self.bot.actions[actions[choice]["id"]](FakeEvent(actions[choice]["value"], user))
        reloaded = FakeBot()
        poll_bot.install(reloaded, poll_bot.Polls(self.path))
        result = FakeEvent(actions[2]["value"])
        reloaded.actions["results"](result)
        self.assertEqual([f["value"] for f in result.posts[0][1]["fields"]], ["1 vote (50%)", "1 vote (50%)"])

    def test_bad_input_is_answered_privately(self):
        for text in ("", '"open', "one two", " ".join(["x"] * 12)):
            event = FakeEvent(text)
            self.bot.commands["poll"](event)
            self.assertEqual((len(event.replies), event.posts), (1, []))
        other = FakeEvent("nope:0")
        self.bot.actions["vote0"](other)
        self.assertEqual(other.replies, ["This poll is over."])

    def test_a_poll_belongs_to_its_channel(self):
        start = FakeEvent("Q A B")
        self.bot.commands["poll"](start)
        elsewhere = FakeEvent(start.posts[0][1]["actions"][0]["value"], channel=11)
        self.bot.actions["vote0"](elsewhere)
        self.assertEqual(elsewhere.replies, ["This poll is over."])

    def test_many_options_use_a_menu(self):
        built = poll_bot.poll_card("id", "Q", list("abcdefgh"))
        self.assertEqual([a["type"] for a in built["actions"]], ["select", "button"])


class StandupTests(unittest.TestCase):
    def test_update_status_and_one_reminder_per_weekday(self):
        with tempfile.TemporaryDirectory() as folder:
            clock = [datetime.datetime(2026, 1, 5, 9, 0)]
            bot = FakeBot()
            standup_bot.install(bot, standup_bot.Standups(pathlib.Path(folder) / "s.json"), "team",
                                standup_bot.parse_time("09:30"), lambda: clock[0])
            bot.ticks[0]()
            self.assertEqual(bot.sent, [])
            clock[0] = clock[0].replace(hour=10)
            bot.ticks[0]()
            bot.ticks[0]()
            self.assertEqual(len(bot.sent), 1)
            update = FakeEvent("parser | tests | review")
            bot.commands["standup"](update)
            self.assertEqual(update.posts[0][1]["status"], "warning")
            status = FakeEvent("status", user=2)
            bot.commands["standup"](status)
            self.assertEqual(status.replies, ["Posted today: user1"])
            clock[0] = datetime.datetime(2026, 1, 10, 10, 0)
            bot.ticks[0]()
            self.assertEqual(len(bot.sent), 1)


class IssueTests(unittest.TestCase):
    ENV = {"GITHUB_REPOS": "Acme/app", "GITHUB_TOKEN": "t", "JIRA_PROJECTS": "OPS", "LINEAR_TEAMS": "ENG",
           "JIRA_URL": "https://acme.example"}

    def test_only_listed_places_are_looked_up(self):
        trackers = issue_bot.Trackers(self.ENV, None)
        text = "acme/app#1 https://github.com/acme/app/pull/2 evil/app#3 OPS-4 ENG-5 XYZ-6 OPS-4 a/../acme/app#7"
        self.assertEqual(trackers.references(text), [("github", "acme/app", "1"), ("github", "acme/app", "2"),
                                                     ("jira", "OPS", "4"), ("linear", "ENG", "5")])

    def test_command_and_unfurl(self):
        def fetch(url, headers, body=None):
            if "github" in url:
                return {"number": 1, "title": "Crash", "state": "open", "html_url": "https://github.com/acme/app/1"}
            if "linear" in url:
                return {"data": {"issue": None}}
            return {"key": "OPS-4", "fields": {"summary": "Disk", "status": {"name": "Done",
                                                                               "statusCategory": {"key": "done"}}}}
        bot = FakeBot()
        issue_bot.install(bot, issue_bot.Trackers(self.ENV, fetch), True)
        event = FakeEvent("OPS-4")
        bot.commands["issue"](event)
        self.assertEqual(event.posts[0][1]["url"], "https://acme.example/browse/OPS-4")
        missing = FakeEvent("ENG-5")
        bot.commands["issue"](missing)
        self.assertIn("does not exist", missing.replies[0])
        message = FakeEvent()
        message.text = "see acme/app#1"
        bot.messages[0](message)
        self.assertEqual(bot.sent[0][1], "acme/app#1: Crash")


def sign(body):
    return hmac.new(SECRET.encode(), body, hashlib.sha256).hexdigest()


class BridgeTests(unittest.TestCase):
    def setUp(self):
        self.posts = []
        env = {"CLACK_WEBHOOK_URL": "http://127.0.0.1/hooks/x"}
        env.update({name.upper().replace("-", "_") + "_SECRET": SECRET for name in bridge.SOURCES})
        self.bridge = bridge.Bridge(env, lambda url, text, card: self.posts.append(card), lambda: 1_000_000)

    def send(self, path, data, headers):
        return self.bridge.handle(path, headers, json.dumps(data).encode())[0]

    def test_every_source_refuses_a_missing_or_wrong_secret(self):
        for name in bridge.SOURCES:
            for headers in ({}, {"Authorization": "Bearer wrong", "X-Gitlab-Token": "wrong", "Linear-Signature": "00",
                                 "X-Hub-Signature": "sha256=00", "X-Hub-Signature-256": "sha256=\u00e9"}):
                self.assertEqual(self.send("/" + name, {}, headers), 401, name)
        self.assertEqual(self.posts, [])

    def test_unset_secret_means_no_path(self):
        small = bridge.Bridge({"CLACK_WEBHOOK_URL": "http://x", "GITHUB_SECRET": SECRET})
        self.assertEqual(small.handle("/gitlab", {"X-Gitlab-Token": ""}, b"{}")[0], 404)
        with self.assertRaises(SystemExit):
            bridge.Bridge({"CLACK_WEBHOOK_URL": "http://x", "GITHUB_SECRET": "short"})

    def github(self, event, data, delivery="1"):
        body = json.dumps(data).encode()
        headers = {"X-GitHub-Event": event, "X-GitHub-Delivery": delivery, "X-Hub-Signature-256": "sha256=" + sign(body)}
        return self.bridge.handle("/github", headers, body)

    def test_github(self):
        run = {"action": "completed", "repository": {"full_name": "a/b"}, "workflow_run": {
            "name": "CI", "conclusion": "failure", "html_url": "https://github.com/a/b/1", "head_branch": "main"}}
        self.assertEqual(self.github("workflow_run", run), (200, "ok"))
        self.assertEqual(self.github("workflow_run", run), (200, "already delivered"))
        self.assertEqual((self.posts[0]["title"], self.posts[0]["status"]), ("CI: failure", "danger"))
        release = {"action": "published", "release": {"tag_name": "v1", "html_url": "https://github.com/a/b/r"}}
        self.assertEqual(self.github("release", release, "2")[0], 200)
        review = {"action": "submitted", "review": {"state": "approved", "html_url": "https://github.com/r"},
                  "pull_request": {"number": 3, "title": "Fix"}}
        self.assertEqual(self.github("pull_request_review", review, "3")[0], 200)
        self.assertEqual(self.posts[-1]["title"], "PR #3 review, approved: Fix")
        self.assertEqual(self.github("star", {}, "4"), (200, "ignored"))
        self.assertEqual(self.github("release", {"action": "published"}, "5")[0], 400)

    def test_gitlab_alerts_kuma_linear_jira(self):
        bearer = {"Authorization": "Bearer " + SECRET}
        self.assertEqual(self.send("/gitlab", {"object_kind": "pipeline", "object_attributes": {
            "id": 7, "status": "failed", "ref": "main"}}, {"X-Gitlab-Token": SECRET}), 200)
        self.assertEqual(self.posts[-1]["status"], "danger")
        alert = {"status": "firing", "commonLabels": {"alertname": "DiskFull", "severity": "critical"},
                 "alerts": [{"status": "firing", "labels": {"instance": "db1"}, "annotations": {"summary": "95%"}}]}
        for path in ("/alertmanager", "/grafana"):
            self.assertEqual(self.send(path, alert, bearer), 200)
            self.assertEqual(self.posts[-1]["title"], "Firing: DiskFull (1)")
        self.assertEqual(self.send("/uptime-kuma", {"heartbeat": {"status": 1}, "monitor": {"name": "Site"}}, bearer),
                         200)
        self.assertEqual(self.posts[-1]["title"], "Site is up")
        for stamp, expected in ((1_000_000, 200), (1_000_000 - bridge.MAX_AGE_MS - 1, 401)):
            body = json.dumps({"type": "Issue", "action": "create", "webhookTimestamp": stamp,
                               "data": {"identifier": "ENG-1", "title": "T"}}).encode()
            self.assertEqual(self.bridge.handle("/linear", {"Linear-Signature": sign(body)}, body)[0], expected)
        body = json.dumps({"webhookEvent": "jira:issue_created", "issue": {
            "key": "OPS-1", "self": "https://acme.example/rest/api/2/issue/1", "fields": {"summary": "S"}}}).encode()
        self.assertEqual(self.bridge.handle("/jira", {"X-Hub-Signature": "sha256=" + sign(body)}, body)[0], 200)
        self.assertEqual(self.posts[-1]["url"], "https://acme.example/browse/OPS-1")

    def test_over_http(self):
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), bridge.make_handler(self.bridge))
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        for length, expected in (("abc", 411), (str(bridge.MAX_BODY_BYTES + 1), 413), ("2", 401)):
            connection = http.client.HTTPConnection(*server.server_address, timeout=5)
            connection.putrequest("POST", "/github")
            connection.putheader("Content-Length", length)
            connection.endheaders(b"{}")
            self.assertEqual(connection.getresponse().status, expected)
            connection.close()


if __name__ == "__main__":
    unittest.main()
