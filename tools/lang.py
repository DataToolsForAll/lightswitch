#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Lightswitch contributors
"""The language files (Lightswitch/lang) and the texts in the source, kept in step.

  python tools/lang.py check            what each file lacks, has too much of or has wrong
  python tools/lang.py check --strict   ... and a missing text is an error too
  python tools/lang.py missing de       the texts German still lacks
  python tools/lang.py update           writes every file again: new texts with an empty
                                        translation, texts the source no longer has taken out
  python tools/lang.py new sv Svenska   starts a file for another language
  python tools/lang.py pseudo <folder>  writes xx.txt there: English with accents, 40% longer, to
                                        see on each page what a long language would do to it

"check" and "update" do the installer's files too (installer/lang/<language>.nsh, from English.nsh).

Texts come from T(L"..."), TC(L"context", L"..."), TN(L"one|many", n) and TLater(L"...") in the
source and from Resources.rc's menus and strings. "// lang: ..." behind a text, or on the line
before it, is a note for the translators and goes into the files. In such a note:
  max 20        a translation of more than 20 characters is reported
  menu settings the text is an item of that menu: its access key (&) must differ from the others'
  place stats   it takes turns with the texts of the same place, which may have the same access key

Nothing but Python 3.8 or later is needed. The build itself doesn't use this: tools/lang-pack.cpp
and the unit tests check the files there. Problems are printed as "file:line: error: ...", and
the exit code is 1 when there is an error.
"""
import difflib
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LANG = ROOT / "Lightswitch" / "lang"
# The files with the machinery itself, whose T(...) are its own
SKIP = {"Lang.hpp", "LangFile.hpp"}
# In Resources.rc, but never seen, or a name
SKIP_TEXTS = {"Notification icon", "Lightswitch"}
CJK = {"ja", "ko", "zh-Hans", "zh-Hant"}


class Text:
    def __init__(self, key, where, line):
        self.key, self.where, self.line = key, where, line
        self.notes, self.menus, self.most, self.place = [], [], 0, ""
        self.places = [where]

    def note(self, text):
        text = text.strip()
        rest = []
        for part in (p.strip() for p in text.split(";")):
            if m := re.fullmatch(r"max (\d+)", part):
                self.most = min(self.most or 999, int(m[1]))
            elif m := re.fullmatch(r"menu ([\w ]+)", part):
                self.menus.append(m[1])
                continue
            elif m := re.fullmatch(r"place (\w+)", part):
                self.place = m[1]
                continue
            if part:
                rest.append(part)
        if rest and "; ".join(rest) not in self.notes:
            self.notes.append("; ".join(rest))


def shown(key):
    """The English a key stands for: without its context"""
    return key.split("##", 1)[1] if "##" in key else key


class Problems:
    def __init__(self):
        self.errors = 0

    def error(self, path, line, what):
        self.errors += 1
        print(f"{name(path)}:{line}: error: {what}")

    def warning(self, path, line, what):
        print(f"{name(path)}:{line}: warning: {what}")


def name(path):
    try:
        return Path(path).resolve().relative_to(ROOT).as_posix()
    except ValueError:
        return Path(path).name


# ---------------------------------------------------------------------------------------------
# The source

TOKEN = re.compile(
    r"""(?P<line_comment>//[^\n]*)|(?P<comment>/\*.*?\*/)|(?P<raw>\b[LuUR8]*R"(?P<tag>[^()\\\s]*)\(.*?\)(?P=tag)")"""
    r"""|(?P<string>\b(?:L|u8|u|U)?"(?:[^"\\\n]|\\.)*"|"(?:[^"\\\n]|\\.)*")|(?P<char>\bL?'(?:[^'\\\n]|\\.)+'|'(?:[^'\\\n]|\\.)+')"""
    r"""|(?P<word>[A-Za-z_]\w*|\d[\w.']*)|(?P<space>\s+)|(?P<other>.)""",
    re.S | re.X,
)
ESCAPES = {"n": "\n", "t": "\t", "\\": "\\", '"': '"', "'": "'", "r": "\r", "0": "\0"}


def unquote(literal):
    body = literal[literal.index('"') + 1 : -1]

    def one(m):
        e = m[1]
        return chr(int(e[1:], 16)) if e[0] in "xuU" else ESCAPES.get(e, e)

    return re.sub(r"\\(x[0-9a-fA-F]+|u[0-9a-fA-F]{4}|U[0-9a-fA-F]{8}|.)", one, body)


def tokens(source):
    line = 1
    for m in TOKEN.finditer(source):
        yield m.lastgroup if m.lastgroup != "tag" else "raw", m[0], line
        line += m[0].count("\n")


def made_once(code, at):
    """Whether the text at code[at] is part of a static or global table: made once, in the language of
    that moment. (By the braces before it: a "{" after ")", "else", "do", "try" or "const" opens code,
    any other a list.)"""
    depth, start = 0, 0
    in_code = False
    for i in range(at - 1, -1, -1):
        t = code[i][1]
        if t in ")]":
            depth += 1
        elif t in "([":
            depth -= 1
        elif t == "}":
            depth += 1
        elif t == "{":
            if depth > 0:
                depth -= 1
                continue
            before = code[i - 1][1] if i else ""
            if before in (")", "else", "do", "try", "const", "noexcept", "override", "mutable", ";", "}", "{", ":") or (
                before not in ("=", ",", "(", "return") and i > 1 and code[i - 2][1] in ("->",)
            ):
                in_code = before not in ("{", ":")
                if in_code:
                    start = i + 1
                    break
            depth = min(depth, 0)
        elif t == ";" and depth <= 0:
            start = i + 1
            in_code = True
            break
    words = [c[1] for c in code[start:at]]
    if "[" in words and words.count("{") and "static" not in words[: words.index("[")]:
        return False
    return in_code and "static" in words[:4]


def from_source(path, problems, texts):
    source = path.read_text(encoding="utf-8-sig")
    code, notes = [], {}  # notes: line -> what a "lang:" comment on it says
    for kind, text, line in tokens(source):
        if kind in ("line_comment", "comment"):
            body = re.sub(r"^\s*\*+", "", text.strip("/*"), flags=re.M)
            if m := re.match(r"\s*<?\s*lang:\s*(.*)", body, re.S):
                notes[line + text.count("\n")] = " ".join(m[1].split())
        elif kind != "space":
            code.append((kind, text, line))
    code_lines = {c[2] for c in code}
    for i, (kind, word, line) in enumerate(code):
        if kind != "word" or word not in ("T", "TC", "TN", "TLater") or i + 2 >= len(code) or code[i + 1][1] != "(":
            continue
        # The arguments, up to the parenthesis that closes them
        args, depth, end = [[]], 0, i + 1
        for j in range(i + 1, len(code)):
            t = code[j][1]
            if code[j][0] == "other" and t in "([{":
                depth += 1
                if depth == 1:
                    continue
            elif code[j][0] == "other" and t in ")]}":
                depth -= 1
                if depth == 0:
                    end = j
                    break
            if t == "," and depth == 1:
                args.append([])
            else:
                args[-1].append(code[j])
        needed = args[:2] if word == "TC" else args[:1]
        literal = [bool(a) and all(t[0] == "string" for t in a) for a in needed]
        if not all(literal):
            if word == "T" and not any(t[0] == "string" for a in needed for t in a):
                continue  # T(entry): the entry has its TLater
            problems.error(path, line, f"{word}() needs plain literals: L\"...\"")
            continue
        parts = ["".join(unquote(t[1]) for t in a) for a in needed]
        key = "##".join(parts)
        if not parts[-1]:
            continue
        if word == "T" and "|" in key:
            problems.error(path, line, 'a text with "|" is for TN()')
        if word == "TN" and "|" not in key:
            problems.error(path, line, "TN() needs a form for one and one for many: L\"one|many\"")
        if word != "TLater" and made_once(code, i):
            problems.error(path, line, "in a table that is made once: mark it with TLater() there, and use T() where it is shown")
        text = texts.setdefault(key, Text(key, path.name, line))
        if path.name not in text.places:
            text.places.append(path.name)
        last = code[end][2]
        for at in range(line, last + 1):
            if at in notes:
                text.note(notes[at])
        if line - 1 in notes and line - 1 not in code_lines:
            text.note(notes[line - 1])


def from_resources(path, texts):
    menu, stack, waiting = None, [], None
    for number, line in enumerate(path.read_text(encoding="utf-8-sig").splitlines(), 1):
        note = re.search(r"//\s*lang:\s*(.*)", line)
        bare = re.sub(r"//.*", "", line) if '"' not in line else re.sub(r'("(?:[^"]|"")*").*?//.*', r"\1", line)
        word = bare.strip().split(" ")[0] if bare.strip() else ""
        found = re.search(r'"((?:[^"]|"")*)"', bare)
        if word == "BEGIN":
            stack.append(waiting)
            waiting = None
        elif word == "END":
            stack.pop()
        elif found and (word in ("POPUP", "MENUITEM") or word.startswith("TXT_")):
            key = found[1].replace('""', '"')
            if key not in SKIP_TEXTS:
                text = texts.setdefault(key, Text(key, path.name, number))
                if note:
                    text.note(note[1])
                if word in ("POPUP", "MENUITEM"):
                    # (a submenu's own items are a menu for themselves)
                    inside = next((s for s in reversed(stack) if s), "")
                    names = {"Notification icon": "tray", "Help and &troubleshooting": "help"}
                    text.menus.append(names.get(inside, inside.replace("&", "").lower()))
                    # The settings button shows the Settings items as one list, then the help submenu and Quit
                    if "CMD_QUIT" in line or key in names:
                        text.menus.append("settings")
            if word == "POPUP":
                waiting = key


def all_texts(problems):
    texts = {}
    for folder in ("common", "Lightswitch"):
        for path in sorted((ROOT / folder).rglob("*")):
            if path.suffix in (".cpp", ".hpp", ".h") and path.name not in SKIP:
                from_source(path, problems, texts)
    from_resources(ROOT / "Lightswitch" / "Resources.rc", texts)
    # The machinery's own two
    for key, note in ((", ", "between the items of a list"), ("%1%%", "a percentage")):
        texts.setdefault(key, Text(key, "Lang.hpp", 1)).note(note)
    # Page by page
    return dict(sorted(texts.items(), key=lambda t: (t[1].where.lower(), t[1].line)))


# ---------------------------------------------------------------------------------------------
# The installer's texts: ${Text} Name "...", as NSIS reads them. A file has every text, those not
# translated yet in English and marked: NSIS has no other way back to English.

SETUP = ROOT / "installer" / "lang"
SETUP_TODO = "; not translated yet"
SETUP_MOST = 1000  # NSIS' own limit is 1023, and names go in


class SetupText:
    def __init__(self, text, line, notes, done):
        self.text, self.line, self.notes, self.done = text, line, notes, done
        self.english = next((n[9:] for n in notes if n.startswith("English: ")), None)

    def values(self):
        """$0, $INSTDIR, ${NAME}, $(^InstallBtn) (but not $\\r, $\\n and $\\")"""
        return sorted(re.findall(r"\$(?:\{\w+\}|\(\^?\w+\)|\w+)", self.text))


def setup_file(path, problems):
    """Name -> SetupText, and its sections: name of the first text in it -> heading"""
    texts, sections, notes, heading = {}, {}, [], None
    for number, line in enumerate(path.read_text(encoding="utf-8-sig").splitlines(), 1):
        line = line.rstrip()
        if m := re.fullmatch(r"; ---- (.*) ----", line):
            heading, notes = m[1], []
        elif line.startswith(";"):
            notes.append(line[1:].strip())
        elif m := re.fullmatch(r'\$\{Text\} (\w+) "(.*)"( *;.*)?', line):
            if m[1] in texts:
                problems.error(path, number, f"{m[1]} is there twice")
            if '"' in m[2].replace('$\\"', ""):
                problems.error(path, number, 'a quotation mark in a text is $\\"')
            if heading:
                sections[m[1]], heading = heading, None
            texts[m[1]] = SetupText(m[2], number, notes, not m[3])
            notes = []
        elif line:
            problems.error(path, number, 'not a comment, and not ${Text} Name "..."')
        else:
            notes = []
    return texts, sections


def setup_languages():
    return [n for n in re.findall(r'^!insertmacro SetupLanguage "(\w+)"', (ROOT / "installer" / "Lightswitch.nsi").read_text(encoding="utf-8"), re.M)
            if n != "English"]


def check_setup(strict, problems):
    english, _ = setup_file(SETUP / "English.nsh", problems)
    for name_ in setup_languages():
        path = SETUP / f"{name_}.nsh"
        if not path.exists():
            problems.error(path, 1, "missing: tools/lang.py update makes it")
            continue
        texts, _ = setup_file(path, problems)
        for key in english:
            if key not in texts:
                problems.error(path, 1, f"lacks {key}: tools/lang.py update adds it")
        for key, text in texts.items():
            if key not in english:
                problems.error(path, text.line, f"{key} isn't in English.nsh")
                continue
            if text.values() != english[key].values():
                problems.error(path, text.line, f"{key}: its values ($0, ${{NAME}}...) differ from the English")
            if len(text.text) > SETUP_MOST:
                problems.error(path, text.line, f"{key} is too long: at most {SETUP_MOST} characters")
            if not text.done and strict:
                problems.error(path, text.line, f"{key} isn't translated")
            if text.english not in (None, english[key].text) or (not text.done and text.text != english[key].text):
                problems.warning(path, text.line, f"{key}: the English is another one now; tools/lang.py update")
        done = sum(1 for k in english if k in texts and texts[k].done)
        print(f"installer, {name_}: {done * 100 // max(len(english), 1)}%, {len(english) - done} missing")


def update_setup(problems):
    english, sections = setup_file(SETUP / "English.nsh", problems)
    for name_ in setup_languages():
        path = SETUP / f"{name_}.nsh"
        old = setup_file(path, problems)[0] if path.exists() else {}
        if problems.errors:
            return
        out = [
            f"; The installer's own texts for {name_} (the rest of its windows is NSIS' own and translated there).",
            f'; To translate one, change what is in quotes and take away "{SETUP_TODO}" behind it.',
            "; What starts with $ or ${ stands for a name or a number and stays; $\\r$\\n is a new line, $\\\" a quotation mark.",
            "; Lines with ; are written anew by tools/lang.py.",
        ]
        done = 0
        for key, text in english.items():
            if key in sections:
                out += ["", f"; ---- {sections[key]} ----"]
            out.append("")
            out += [f"; {n}" for n in text.notes]
            was = old.get(key)
            if was and was.done and was.english in (None, text.text):
                done += 1
                out += [f"; English: {text.text}", f'${{Text}} {key} "{was.text}"']
                continue
            if was and was.done:
                out += [f"; before: {was.english}", f"; before: {was.text}"]
            elif was:
                out += [f"; {n}" for n in was.notes if n.startswith("before: ")]
            out.append(f'${{Text}} {key} "{text.text}" {SETUP_TODO}')
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(out) + "\n")
        print(f"{name(path)}: {len(english)} texts, {len(english) - done} still to translate")


# ---------------------------------------------------------------------------------------------
# A language file


class File:
    def __init__(self, path):
        self.path, self.code, self.name = path, "", ""
        self.entries = {}  # English -> (translation, line, the translator's own notes)
        self.before = {}  # English -> the lines that say what it was before, until it is translated

    def read(self, problems):
        english, english_line, notes, before = None, 0, [], []
        for number, line in enumerate(self.path.read_text(encoding="utf-8-sig").splitlines(), 1):
            line = line.rstrip()
            if line.startswith("# note:"):
                notes.append(line)
            if line.startswith("# before:"):
                before.append(line)
            if not line or line.startswith("#"):
                continue
            what, colon, rest = line.partition(":")
            rest = unescape(rest.lstrip(" "))
            if not colon:
                problems.error(self.path, number, 'not a comment, and not "en:" or a translation')
            elif what == "language":
                self.code = rest
            elif what == "name":
                self.name = rest
            elif rest is None:
                problems.error(self.path, number, "a \\ that isn't \\n, \\t, \\s or \\\\")
                english = None
            elif what == "en":
                if rest in self.entries:
                    problems.error(self.path, number, f"the same English text as on line {self.entries[rest][1] - 1}")
                english = rest
            elif what == self.code and english is not None:
                self.entries.setdefault(english, (rest, number, notes))
                if before:
                    self.before.setdefault(english, before)
                english, notes, before = None, [], []
            else:
                problems.error(self.path, number, f'"{what}:" isn\'t "en:" nor "{self.code}:"')
        if self.code + ".txt" != self.path.name:
            problems.error(self.path, 1, f'the file says it is "{self.code}"')
        return self

    def write(self, texts):
        out = [
            f"# Lightswitch in {self.name}. How to translate: CONTRIBUTING.md, \"Translations\".",
            "# Under each English text (en:) comes its translation; an empty one shows the English.",
            "# %1, %2... are values and stay as they are, in any order; %% is a percent sign.",
            "# \\n is a line break, \\s a space at an end; & is before the letter that is the access key.",
            f"# \"one|many\": this language has {forms(self.code)} form{'s' if forms(self.code) > 1 else ''}, with | between.",
            "# Lines with # are written anew by tools/lang.py, but for those with \"# note:\".",
            f"language: {self.code}",
            f"name: {self.name}",
        ]
        gone = {k: v for k, v in self.entries.items() if k not in texts and v[0]}
        page = None
        for key, text in texts.items():
            if text.where != page:
                page = text.where
                out += ["", f"# ---- {page} ----"]
            out.append("")
            out += [f"# {n}" for n in text.notes]
            if "##" in key:
                out.append(f"# (\"{key.split('##')[0]}##\" only tells it from the same English elsewhere: it isn't shown)")
            translation, _, notes = self.entries.get(key, ("", 0, []))
            if not translation:
                near = difflib.get_close_matches(key, gone, 1, 0.75)
                if near:
                    out += [f"# before: {escape(near[0])}", f"# before: {escape(gone[near[0]][0])}"]
                else:
                    out += self.before.get(key, [])  # (from an earlier run: the old translation is nowhere else)
            out += notes
            out += [f"en: {escape(key)}", f"{self.code}: {escape(translation)}".rstrip()]
        with open(self.path, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(out) + "\n")


def escape(text):
    text = text.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")
    if text.startswith(" "):
        text = "\\s" + text[1:]
    if text.endswith(" "):
        text = text[:-1] + "\\s"
    return text


def unescape(text):
    if re.search(r"\\([^nts\\]|$)", re.sub(r"\\\\", "", text)):
        return None
    return re.sub(r"\\(.)", lambda m: {"n": "\n", "t": "\t", "s": " ", "\\": "\\"}[m[1]], text)


def forms(code):
    return 1 if code in CJK else 3 if code in ("pl", "ru", "uk") else 2


def numbered(text):
    return set(re.findall(r"%([1-9])", re.sub(r"%%", "", text)))


def broken(code, key, text):
    """As lang_file::Broken in Lightswitch/LangFile.hpp, which the build and the tests go by"""
    english = shown(key)
    if "|" not in english:
        if "|" in text:
            return 'has a "|", the English doesn\'t'
        if lost := numbered(english) - numbered(text):
            return "lacks %" + ", %".join(sorted(lost))
        if added := numbered(text) - numbered(english):
            return "has %" + ", %".join(sorted(added)) + ", the English doesn't"
        others = lambda s: re.findall(r"%([%a-zA-Z])", s)
        if others(english) != others(text):
            return "its % signs differ from the English"
    else:
        have, needed = text.split("|"), numbered(english.split("|")[-1])
        if len(have) not in (1, forms(code)):
            return f"has {len(have)} forms, this language needs {forms(code)}"
        for i, form in enumerate(have):
            only_one = len(have) > 1 and i == 0 and code not in ("fr", "pt-BR", "ru", "uk")
            if lost := needed - numbered(form) - ({"1"} if only_one else set()):
                return f"form {i + 1} lacks %" + ", %".join(sorted(lost))
            if added := numbered(form) - numbered(english):
                return "has %" + ", %".join(sorted(added)) + ", the English doesn't"
    keys = lambda s: len(re.findall(r"&[^&]", s.replace("&&", "")))
    if keys(text) > 1 and keys(text) > keys(english):
        return "has more than one access key (&)"
    if keys(text) and not keys(english):
        return "has an access key (&), the English doesn't"
    return ""


def access_key(text):
    m = re.search(r"&([^&])", text.replace("&&", ""))
    return m[1].lower() if m else ""


def width(text):
    """In Latin letters: a Chinese, Japanese or Korean one is nearly two wide"""
    return sum(1.8 if ord(c) >= 0x2E80 else 1 for c in re.sub(r"&(.)", r"\1", text))


def check_keys(path, menus, texts, lookup, problems, line_of):
    for menu, items in menus.items():
        used = {}
        for key in items:
            letter = access_key(lookup(key))
            if letter and letter in used and texts[key].place and texts[key].place == texts[used[letter]].place:
                continue
            if letter and letter in used:
                problems.warning(path, line_of(key), f'"{lookup(key)}" and "{lookup(used[letter])}" have the same access key in the {menu} menu')
            elif letter:
                used[letter] = key


def check(strict):
    problems = Problems()
    texts = all_texts(problems)
    menus = {}
    for key, text in texts.items():
        for menu in text.menus:
            menus.setdefault(menu, [])
            if key not in menus[menu]:
                menus[menu].append(key)
    check_keys(ROOT / "Lightswitch" / "Resources.rc", menus, texts, shown, problems, lambda k: texts[k].line)
    print(f"{len(texts)} texts in the source")
    for path in sorted(LANG.glob("*.txt")):
        file = File(path).read(problems)
        done = missing = 0
        for key, text in texts.items():
            translation, line, _ = file.entries.get(key, ("", 0, []))
            if not translation:
                missing += 1
                if strict:
                    problems.error(path, line or 1, f'not translated: "{escape(shown(key))}"')
                continue
            done += 1
            if why := broken(file.code, key, translation):
                problems.error(path, line, why)
            for form, english in zip(translation.split("|"), [max(shown(key).split("|"), key=len)] * 9):
                if text.most and width(form) > text.most:
                    problems.warning(path, line, f'"{form}" is too long: at most {text.most} letters fit')
                elif not text.most and len(english) <= 24 and width(form) > max(len(english) * 1.6, len(english) + 10):
                    problems.warning(path, line, f'"{escape(form)}" is much longer than the English: see that it fits')
        for key, (translation, line, _) in file.entries.items():
            if key not in texts:
                problems.warning(path, line, f'no longer in the source: "{escape(key)}"')
                # (the build checks every line of the file, and would stop at this one)
                if translation and (why := broken(file.code, key, translation)):
                    problems.error(path, line, why)
        check_keys(path, menus, texts, lambda k: file.entries.get(k, ("",))[0] or shown(k), problems, lambda k: file.entries.get(k, ("", 1))[1])
        print(f"{file.code:8} {done * 100 // max(len(texts), 1):3}%  {missing} missing")
    check_setup(strict, problems)
    print("no errors" if not problems.errors else f"{problems.errors} errors")
    return 1 if problems.errors else 0


ACCENTS = str.maketrans("AaCcDdEeGgHhIiJjKkLlNnOoRrSsTtUuWwYyZz", "ÅåÇçĐđÉéĜĝĤĥÎîĴĵĶķĹĺÑñÖöŔŕŠšŢţÛûŴŵÝýŽž")


def pseudo(folder):
    problems = Problems()
    texts = all_texts(problems)

    def longer(text):
        out = "".join(p if re.fullmatch(r"%[%1-9a-z]", p) else p.translate(ACCENTS) for p in re.split(r"(%[%1-9a-z])", text))
        letters = len(re.sub(r"%.|&", "", text))
        pad, word = "", "éxţŕå löñĝ "
        while len(pad) < letters * 0.4 - 1:
            pad += word[len(pad) % len(word)]
        pad = pad.strip()
        if letters < 3:
            return out
        return f"{out}{' ' if len(pad) > 4 else ''}{pad}"

    file = File(Path(folder) / "xx.txt")
    file.code, file.name = "xx", "Šåmþļé"
    for key in texts:
        file.entries[key] = ("|".join(longer(f) for f in shown(key).split("|")), 0, [])
    file.path.parent.mkdir(parents=True, exist_ok=True)
    file.write(texts)
    return 0


def main(args):
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    command = args[0] if args else "check"
    if command == "check":
        return check("--strict" in args)
    if command == "pseudo" and len(args) == 2:
        return pseudo(args[1])
    problems = Problems()
    if command == "missing" and len(args) == 2:
        file = File(LANG / f"{args[1]}.txt").read(problems)
        for key in all_texts(problems):
            if not file.entries.get(key, ("",))[0]:
                print(escape(key))
        return 1 if problems.errors else 0
    if command == "new" and len(args) == 3 and not (LANG / f"{args[1]}.txt").exists():
        file = File(LANG / f"{args[1]}.txt")
        file.code, file.name = args[1], args[2]
        file.write(all_texts(problems))
        return 0
    if command == "update":
        texts = all_texts(problems)
        for path in sorted(LANG.glob("*.txt")):
            file = File(path).read(problems)
            if problems.errors:
                print("nothing written: first the errors above")
                return 1
            file.write(texts)
            done = sum(1 for k in texts if file.entries.get(k, ("",))[0])
            print(f"{name(path)}: {len(texts)} texts, {len(texts) - done} still to translate")
        update_setup(problems)
        return 1 if problems.errors else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
