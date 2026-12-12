#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Carry Veusz' translations over to Feusz' (plan §8.1).

Feusz' interface keeps Veusz' wording where it does the same thing, so
most of its texts are Veusz' texts. For each text of a Feusz translation
(translations/feusz_<language>.ts, made by the update_translations
target) that has no translation yet, this takes Veusz' translation of the
same text (veusz/translation/veusz-strings_<language>.ts):

- Veusz' Python placeholders (%s, %(name)s, {}, {0}, {name}) are read as
  Qt's %1, %2, ... in the order they come in Veusz' text, in its
  translation alike;
- Veusz' "..." matches Feusz' "…";
- a translation of the same class (context) is preferred, otherwise the
  one most often given.

Translations already there are never changed, so it can be run again
after Feusz' texts change. Veusz' unfinished translations are not used.

    python tools/translations/import_veusz.py <veusz>/translation [translations]
"""

import argparse
import collections
import pathlib
import re
import sys
import xml.etree.ElementTree as ET

LANGUAGES = ["de_DE", "fr_FR", "it_IT", "ja", "pt_BR", "ru_RU", "zh_CN"]

# Python's %-formatting and str.format() fields, and %% (a percent sign)
_PLACEHOLDER = re.compile(
    r"%%|%(?:\((?P<name>\w+)\))?[-#0 +]*(?:\d+|\*)?(?:\.\d+)?[sidfgeExXrcou]"
    r"|\{\{|\}\}|\{(?P<field>[\w.]*)(?:![rsa])?(?::[^{}]*)?\}"
)


def qt_placeholders(text, names=None):
    """`text` with Python placeholders as %1, %2... (in order), and the
    names given to them (a field's name, or its number); None if
    `names` is given and `text` uses one not in it.

    >>> qt_placeholders("%i bytes read in %i seconds")
    ('%1 bytes read in %2 seconds', ['#0', '#1'])
    >>> qt_placeholders("{} of {name}, 100%%")
    ('%1 of %2, 100%', ['#0', 'name'])
    >>> qt_placeholders("%(b)s, %(a)s", ["a", "b"])
    ('%2, %1', ['a', 'b'])
    >>> qt_placeholders("%(c)s", ["a"])[0] is None
    True
    """
    order = [] if names is None else list(names)
    fixed = names is not None
    auto = 0
    out = []
    last = 0
    for m in _PLACEHOLDER.finditer(text):
        out.append(text[last:m.start()])
        last = m.end()
        token = m.group(0)
        if token == "%%":
            out.append("%")
            continue
        if token in ("{{", "}}"):
            out.append(token[0])
            continue
        if token.startswith("%"):
            key = m.group("name")
        else:
            key = m.group("field")
        if not key:
            # (positional: the next one)
            key = "#%d" % auto
            auto += 1
        elif key.isdigit():
            key = "#" + key
        if key not in order:
            if fixed:
                return None, order
            order.append(key)
        out.append("%%%d" % (order.index(key) + 1))
    out.append(text[last:])
    return "".join(out), order


def has_qt_placeholder(text):
    return re.search(r"%\d", text) is not None


def read_veusz(path):
    """{Feusz-style source: [(context, translation)]} of the finished
    translations in a Veusz .ts file."""
    found = collections.defaultdict(list)
    for context in ET.parse(path).getroot().iter("context"):
        name = context.findtext("name") or ""
        for message in context.iter("message"):
            if message.get("numerus") == "yes":
                continue
            source = message.findtext("source")
            tr = message.find("translation")
            if source is None or tr is None or tr.get("type") or not (tr.text or "").strip():
                continue
            # (a text with Qt placeholders of its own is left as it is)
            if has_qt_placeholder(source):
                src, trans = source, tr.text
            else:
                src, names = qt_placeholders(source)
                trans, _ = qt_placeholders(tr.text, names)
                if trans is None:
                    continue
            found[src].append((name, trans))
            if "..." in src:
                found[src.replace("...", "…")].append((name, trans.replace("...", "…")))
    return found


def class_name(context):
    return context.rsplit("::", 1)[-1]


def choose(candidates, context):
    same = [t for c, t in candidates if class_name(c) == class_name(context)]
    pool = same or [t for _, t in candidates]
    return collections.Counter(pool).most_common(1)[0][0]


def write_ts(tree, path):
    ET.indent(tree, space="    ")
    body = ET.tostring(tree.getroot(), encoding="unicode")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write('<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>\n')
        f.write(body)
        f.write("\n")


def import_language(veusz_ts, feusz_ts):
    veusz = read_veusz(veusz_ts)
    tree = ET.parse(feusz_ts)
    filled = total = 0
    for context in tree.getroot().iter("context"):
        name = context.findtext("name") or ""
        for message in context.iter("message"):
            if message.get("numerus") == "yes":
                continue
            total += 1
            tr = message.find("translation")
            if tr is None or not tr.get("type") == "unfinished" or (tr.text or "").strip():
                continue
            candidates = veusz.get(message.findtext("source") or "")
            if not candidates:
                continue
            tr.text = choose(candidates, name)
            del tr.attrib["type"]
            filled += 1
    write_ts(tree, feusz_ts)
    return filled, total


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("veusz", type=pathlib.Path, help="Veusz' translation folder")
    here = pathlib.Path(__file__).resolve().parents[2] / "translations"
    parser.add_argument("feusz", type=pathlib.Path, nargs="?", default=here,
                        help="Feusz' translation folder")
    args = parser.parse_args()
    for language in LANGUAGES:
        v = args.veusz / ("veusz-strings_%s.ts" % language)
        f = args.feusz / ("feusz_%s.ts" % language)
        if not v.exists() or not f.exists():
            print("%s: skipped (%s missing)" % (language, v if not v.exists() else f))
            continue
        filled, total = import_language(v, f)
        print("%s: %d of %d texts translated from Veusz" % (language, filled, total))
    return 0


if __name__ == "__main__":
    sys.exit(main())
