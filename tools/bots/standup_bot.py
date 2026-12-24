#!/usr/bin/env python3
"""Daily standups.

    /standup finished the parser | writing tests | waiting for review
    /standup status

Set STANDUP_CHANNEL (a channel the bot is in) and STANDUP_TIME (HH:MM, local time)
for a reminder on weekdays.
"""

import datetime
import json
import os
import pathlib

from clack_bot import Bot, write_atomic
from clack_cards import card

HEADINGS = ("Done", "Next", "Blocked by")


class Standups:
    def __init__(self, path):
        self._path = pathlib.Path(path)
        self._state = json.loads(self._path.read_text("utf-8")) if self._path.exists() else {}

    def _day(self, today):
        if self._state.get("day") != today.isoformat():
            self._state = {"day": today.isoformat(), "posted": {}, "is_reminded": False}
        return self._state

    def _save(self):
        write_atomic(self._path, json.dumps(self._state, ensure_ascii=False))

    def note(self, today, channel_id, user_name):
        names = self._day(today)["posted"].setdefault(str(channel_id), [])
        if user_name not in names:
            names.append(user_name)
        self._save()

    def posted(self, today, channel_id):
        return list(self._day(today)["posted"].get(str(channel_id), []))

    def is_reminder_due(self, now, at):
        is_time = now.weekday() < 5 and now.time() >= at
        return is_time and not self._day(now.date())["is_reminded"]

    def mark_reminded(self, today):
        self._day(today)["is_reminded"] = True
        self._save()


def parse_update(text):
    """[(heading, text)] from 'done | next | blockers'; empty parts are left out."""
    parts = [p.strip() for p in text.split("|", len(HEADINGS) - 1)]
    return [(heading, part) for heading, part in zip(HEADINGS, parts) if part]


def parse_time(text):
    return datetime.datetime.strptime(text, "%H:%M").time()


def install(bot, standups, channel_name="", at=None, now=datetime.datetime.now):
    @bot.command("standup", usage="done | next | blockers", description="Post your standup, or 'status'")
    def standup(event):
        today = now().date()
        if event.value.strip().lower() == "status":
            names = standups.posted(today, event.channel_id)
            event.reply("Posted today: " + ", ".join(names) if names else "Nobody has posted today.")
            return
        update = parse_update(event.value)
        if not update:
            event.reply("Use: /standup what you did | what is next | what blocks you")
            return
        is_blocked = any(heading == HEADINGS[2] for heading, _ in update)
        body = "\n\n".join(f"**{heading}**\n{text}" for heading, text in update)
        event.announce(f"Standup from {event.user_name}: " + "; ".join(text for _, text in update),
                       card(f"Standup: {event.user_name}", body, status="warning" if is_blocked else "success"))
        standups.note(today, event.channel_id, event.user_name)

    if channel_name and at is not None:
        @bot.every(20)
        def remind():
            moment = now()
            channel_id = bot.channel_id(channel_name)
            if channel_id is None or not standups.is_reminder_due(moment, at):
                return
            bot.send(channel_id, "Standup time! Use /standup done | next | blockers",
                     card("Standup time", "Post yours with `/standup done | next | blockers`.", status="info"))
            standups.mark_reminded(moment.date())


if __name__ == "__main__":
    main_bot = Bot.from_env()
    install(main_bot, Standups(os.environ.get("STANDUP_STATE_FILE", "standup.json")),
            os.environ.get("STANDUP_CHANNEL", ""), parse_time(os.environ.get("STANDUP_TIME", "09:30")))
    main_bot.run()
