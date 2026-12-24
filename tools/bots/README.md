# Clack bots

Starter bots in Python and C, ready-made integrations, and the small library they share. The Python code needs Python 3.9 or later and no packages.

| File | What it does |
| :--- | :--- |
| `template_bot.py`, `template_bot.c` | Starting points: one command, one card, one button |
| `poll_bot.py` | `/poll "Lunch?" "Pizza" "Sushi"` |
| `standup_bot.py` | `/standup done \| next \| blockers`, `/standup status`, and a weekday reminder |
| `issue_bot.py` | `/issue owner/repo#12` or `/issue OPS-12`: GitHub Issues, Jira and Linear, with optional unfurling |
| `bridge.py` | GitHub, GitLab, Alertmanager, Grafana, Uptime Kuma, Linear and Jira webhooks as Clack cards |
| `clack_bot.py` | The bot framework, over `libclack_client` |
| `clack_cards.py` | Builds cards within the server's limits and posts to incoming webhooks |

How bots, permissions, cards and webhooks work: [`documentation/bots.md`](../../documentation/bots.md).

## Run a bot

1. In Clack, open **Admin Console → Apps & Integrations** and create a bot. Its token goes to your clipboard and is shown only once.
2. Select the bot, type a channel name and choose **Add to channel**. A bot sees nothing outside its channels.
3. Build the client library: `cmake --preset release && cmake --build build/release --target clack_client`. The Python code finds it there, next to `clack_bot.py`, or at `CLACK_CLIENT_LIB`. Use a release build: Python cannot load the debug one, which is built with AddressSanitizer.
4. Start it:

```sh
export CLACK_HOST=chat.example.com CLACK_BOT_NAME=pollbot
read -rs CLACK_BOT_TOKEN && export CLACK_BOT_TOKEN    # paste the token; it stays out of your shell history
python3 tools/bots/poll_bot.py
```

| Variable | Default | |
| :--- | :--- | :--- |
| `CLACK_HOST`, `CLACK_BOT_NAME`, `CLACK_BOT_TOKEN` | | Required |
| `CLACK_PORT` | `7200` | |
| `CLACK_TLS` | `1` | `0` only for a server without TLS |
| `CLACK_HUB_KEY_FILE` | `<bot name>.hubkey` | Python: the server's key, saved on first contact and checked from then on |
| `CLACK_HUB_KEY` | | C template: the same key as 64 hex digits |

The C template is the `clack_template_bot` CMake target.

### Per bot

- **`poll_bot.py`** needs *Post messages* and *Commands & buttons*. Votes are kept in `POLL_STATE_FILE` (`polls.json`). A posted card cannot change, so voters get the current count privately and anyone can post the results.
- **`standup_bot.py`** needs the same two. `STANDUP_CHANNEL` and `STANDUP_TIME` (`09:30`, local time) turn the reminder on. State is in `STANDUP_STATE_FILE`.
- **`issue_bot.py`** needs the same two, plus *Read messages* when `ISSUE_UNFURL=1`. It looks up only what you list:
  - GitHub: `GITHUB_REPOS=acme/app,acme/site`, and `GITHUB_TOKEN` for private ones;
  - Jira: `JIRA_PROJECTS=OPS`, `JIRA_URL`, `JIRA_EMAIL`, `JIRA_API_TOKEN`;
  - Linear: `LINEAR_TEAMS=ENG`, `LINEAR_API_KEY`.

  Everyone in the channel sees what it posts, so list only what all of them may read. Clack messages between people are end-to-end encrypted and a bot never receives those, so unfurling works only on messages sent unencrypted. In encrypted channels use `/issue`.

## Run the bridge

`bridge.py` checks the signature or token of each request, turns the event into a card and posts it to a Clack incoming webhook. It does not need `libclack_client`.

```sh
export CLACK_WEBHOOK_URL=https://chat.example.com/hooks/...   # Admin Console → Apps & Integrations
export GITHUB_SECRET=$(openssl rand -hex 32)                  # give GitHub the same value
python3 tools/bots/bridge.py
```

It listens on `127.0.0.1:9400` (`BRIDGE_HOST`, `BRIDGE_PORT`), so put an HTTPS proxy in front. A path exists only when its secret is set. To send one source to another channel, set its own `<SOURCE>_WEBHOOK_URL`, such as `GITHUB_WEBHOOK_URL`.

| Path | Secret | Set it in |
| :--- | :--- | :--- |
| `/github` | `GITHUB_SECRET` | Webhook → Secret, content type `application/json`. Events: pull requests, pull request reviews, workflow runs, releases, issues |
| `/gitlab` | `GITLAB_SECRET` | Webhook → Secret token. Merge requests, issues, pipelines, releases |
| `/linear` | `LINEAR_SECRET` | Linear creates it: copy the webhook's signing secret |
| `/jira` | `JIRA_SECRET` | Webhook → Secret |
| `/alertmanager` | `ALERTMANAGER_SECRET` | `webhook_configs` → `http_config` → `authorization` → `credentials` |
| `/grafana` | `GRAFANA_SECRET` | Webhook contact point → Authorization header, scheme `Bearer` |
| `/uptime-kuma` | `UPTIME_KUMA_SECRET` | Webhook notification → additional headers: `{"Authorization": "Bearer <secret>"}` |

Services that can post Slack-format messages do not need the bridge: give them the Clack webhook URL directly.

## Write your own

```python
from clack_bot import Bot
from clack_cards import button, card

bot = Bot.from_env()

@bot.command("deploy", usage="<environment>", description="Deploy the app")
def deploy(event):
    if event.value not in ("staging", "production"):
        event.reply("Use: /deploy staging, or /deploy production")      # only the caller sees this
        return
    event.announce(f"Deploy to {event.value}?",                         # shown where cards are not
                   card(f"Deploy to {event.value}?", status="warning",
                        actions=[button("confirm", "Deploy", event.value)]))

@bot.action("confirm")
def confirm(event):
    event.reply("Starting...")

bot.run()
```

- Anyone in the channel can press a button. Check `event.user_id` before doing something that matters.
- Answer within 15 minutes, at most 5 times per command or press.
- Handlers run one at a time, so keep them short.
- `@bot.on_message` gets new messages (*Read messages*), and `@bot.every(seconds)` runs on a timer.

Tests: `python3 -B tools/bots/tests/test_bots.py`, also run by `ctest` as `bots_python`.
