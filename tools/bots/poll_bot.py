#!/usr/bin/env python3
"""Quick polls: /poll "Lunch?" "Pizza" "Sushi". One vote per person; voting again changes it."""

import json
import os
import pathlib
import secrets
import shlex

from clack_bot import Bot, write_atomic
from clack_cards import MAX_OPTIONS, button, card, clip, select

MAX_POLLS = 200
MAX_BUTTON_OPTIONS = 4


class Polls:
    def __init__(self, path):
        self._path = pathlib.Path(path)
        self._polls = json.loads(self._path.read_text("utf-8")) if self._path.exists() else {}

    def _save(self):
        write_atomic(self._path, json.dumps(self._polls, ensure_ascii=False))

    def create(self, question, options, channel_id):
        poll_id = secrets.token_hex(6)
        self._polls[poll_id] = {"question": question, "options": options, "channel": channel_id, "votes": {}}
        while len(self._polls) > MAX_POLLS:
            self._polls.pop(next(iter(self._polls)))
        self._save()
        return poll_id

    def find(self, poll_id, channel_id):
        poll = self._polls.get(poll_id)
        return poll if poll is not None and poll["channel"] == channel_id else None

    def vote(self, poll, user_id, option):
        poll["votes"][str(user_id)] = option
        self._save()


def parse_poll(text):
    """(question, options) from the command's text; ValueError with a hint when it is not a poll."""
    try:
        parts = [clip(p, 48) for p in shlex.split(text.replace("\u201c", '"').replace("\u201d", '"'))]
    except ValueError:
        raise ValueError("A quote is not closed.")
    parts = [p for p in parts if p]
    if len(parts) < 3 or len(parts) > MAX_OPTIONS + 1:
        raise ValueError(f'Use: /poll "Question" "Option 1" "Option 2" (2 to {MAX_OPTIONS} options).')
    return parts[0], parts[1:]


def tally(poll):
    counts = [0] * len(poll["options"])
    for option in poll["votes"].values():
        counts[option] += 1
    return counts


def poll_card(poll_id, question, options):
    if len(options) <= MAX_BUTTON_OPTIONS:
        votes = [button(f"vote{i}", name, f"{poll_id}:{i}") for i, name in enumerate(options)]
    else:
        votes = [select("vote", "Vote", [(name, f"{poll_id}:{i}") for i, name in enumerate(options)])]
    return card(question, "One vote per person. Voting again changes your vote.", status="info",
                actions=votes + [button("results", "Post results", poll_id)])


def results_card(poll):
    counts = tally(poll)
    total = sum(counts)
    rows = [(name, f"{n} vote{'' if n == 1 else 's'} ({100 * n // total if total else 0}%)")
            for name, n in zip(poll["options"], counts)]
    return card(poll["question"], f"{total} vote{'' if total == 1 else 's'} so far", status="success", fields=rows)


def install(bot, polls):
    @bot.command("poll", usage='"question" "option" "option"...', description="Start a quick poll")
    def start(event):
        try:
            question, options = parse_poll(event.value)
        except ValueError as error:
            event.reply(str(error))
            return
        poll_id = polls.create(question, options, event.channel_id)
        event.announce(f"Poll from {event.user_name}: {question} ({' / '.join(options)})",
                       poll_card(poll_id, question, options))

    def vote(event):
        poll_id, _, index = event.value.partition(":")
        poll = polls.find(poll_id, event.channel_id)
        if poll is None or not index.isdigit() or int(index) >= len(poll["options"]):
            event.reply("This poll is over.")
            return
        polls.vote(poll, event.user_id, int(index))
        counts = ", ".join(f"{name}: {n}" for name, n in zip(poll["options"], tally(poll)))
        event.reply(f"You voted for {poll['options'][int(index)]}. {counts}")

    for i in range(MAX_BUTTON_OPTIONS):
        bot.action(f"vote{i}")(vote)
    bot.action("vote")(vote)

    @bot.action("results")
    def results(event):
        poll = polls.find(event.value, event.channel_id)
        if poll is None:
            event.reply("This poll is over.")
            return
        event.announce(f"Results: {poll['question']}", results_card(poll))


if __name__ == "__main__":
    main_bot = Bot.from_env()
    install(main_bot, Polls(os.environ.get("POLL_STATE_FILE", "polls.json")))
    main_bot.run()
