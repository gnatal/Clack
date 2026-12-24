#!/usr/bin/env python3
"""Starter bot: copy this file and change the handlers."""

from clack_bot import Bot
from clack_cards import button, card

bot = Bot.from_env()


@bot.command("hello", usage="[name]", description="Say hello")
def hello(event):
    name = event.value or event.user_name
    event.announce(
        f"Hello, {name}!",
        card(f"Hello, {name}!", "This card came from template_bot.py.", status="success",
             fields=[("Asked by", event.user_name)], actions=[button("wave", "Wave back", "wave")]),
    )


@bot.action("wave")
def wave(event):
    event.reply("You waved. Only you can see this.")


if __name__ == "__main__":
    bot.run()
