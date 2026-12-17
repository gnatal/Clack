#!/usr/bin/env python3
"""Part 22: regenerate locales/en.json from every TR("...") in src/.

en.json is the msgid list: each English string maps to itself. Other
catalogs translate a subset of it; the client falls back to English.

  tools/i18n/extract.py          rewrite locales/en.json
  tools/i18n/extract.py --check  exit 1 if en.json is stale, or if a
                                 locale has keys en.json does not
"""
import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TR_CALL = re.compile(r'TR\(((?:\s*"(?:[^"\\]|\\.)*"\s*)+)\)')
LITERAL = re.compile(r'"((?:[^"\\]|\\.)*)"')
# Labels kept in tables and passed through TR() by index.
TABLE_IDS = ["Appearance", "Display", "Profile", "Audio & Video", "Account", "Notifications", "Security",
             "About & Language"]


def unescape(text):
    return text.encode("utf-8").decode("unicode_escape").encode("latin-1").decode("utf-8")


def collect():
    ids = []
    for path in sorted(glob.glob(os.path.join(ROOT, "src", "**", "*.c"), recursive=True)):
        with open(path, encoding="utf-8") as f:
            source = f.read()
        for match in TR_CALL.finditer(source):
            msgid = unescape("".join(LITERAL.findall(match.group(1))))
            if msgid not in ids:
                ids.append(msgid)
    for msgid in TABLE_IDS:
        if msgid not in ids:
            ids.append(msgid)
    return ids


def render(ids):
    doc = {
        "_meta": {"language": "en", "name": "English", "direction": "ltr"},
        "messages": {msgid: msgid for msgid in sorted(ids)},
    }
    return json.dumps(doc, ensure_ascii=False, indent=2) + "\n"


def main():
    en_path = os.path.join(ROOT, "locales", "en.json")
    text = render(collect())
    if "--check" not in sys.argv:
        with open(en_path, "w", encoding="utf-8") as f:
            f.write(text)
        return 0
    status = 0
    with open(en_path, encoding="utf-8") as f:
        if f.read() != text:
            print("locales/en.json is stale: run tools/i18n/extract.py")
            status = 1
    known = set(json.loads(text)["messages"])
    for path in sorted(glob.glob(os.path.join(ROOT, "locales", "*.json"))):
        with open(path, encoding="utf-8") as f:
            stale = set(json.load(f)["messages"]) - known
        if stale:
            print(f"{os.path.basename(path)}: unknown msgids {sorted(stale)}")
            status = 1
    return status


if __name__ == "__main__":
    sys.exit(main())
