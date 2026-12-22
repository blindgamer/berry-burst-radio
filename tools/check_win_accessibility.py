#!/usr/bin/env python3
"""Screen reader check for the Windows source, run by every Windows build (win.mk).

NVDA, JAWS, Narrator and the other Windows screen readers read standard Windows controls everywhere. A control the
app draws itself (owner-drawn) can go silent: the radio menus did, December 2026. This check stops the build when:
  - any control is owner-drawn (OWNERDRAW styles, WM_DRAWITEM, WM_MEASUREITEM, DRAWITEMSTRUCT and the like);
  - a combo box, edit box, slider, list or tree has no accessible name, or a button or check box has no text;
  - such a control is not a Tab stop;
  - the Type of radio, Brand and Model choices are not lists. They must be standard list views, as the first
    release's radio lists were: as combo boxes (owner-drawn, then standard) testers' screen readers did not read
    them, December 2026.
Usage: python3 tools/check_win_accessibility.py   (prints the problems; exit code 1 when there are any)
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
WIN = ROOT / "win"

OWNER_DRAWN = re.compile(r"\b(\w*OWNERDRAW\w*|WM_DRAWITEM|WM_MEASUREITEM|DRAWITEMSTRUCT|MEASUREITEMSTRUCT|ODT_\w+)\b")
# Page helpers whose first argument is the accessible name (or the visible text, for buttons and check boxes)
NAMED_HELPERS = ("addCombo", "addEdit", "addTrackbar", "addList", "addButton", "addCheck")
# The radio choice on each page that has it: these must be made with addList (standard list views).
RADIO_LISTS = {"ui_now.cpp": ("type_", "brand_", "model_"), "ui_sound.cpp": ("type_", "brand_", "model_")}
INTERACTIVE_CLASSES = ("WC_COMBOBOXW", "WC_EDITW", "TRACKBAR_CLASSW", "WC_LISTVIEWW", "WC_TREEVIEWW", "WC_BUTTONW")


def strip_comments(text):
    """Blanks out comments (keeping line breaks, so line numbers stay right) and leaves strings alone."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c == '"' or (c == "L" and i + 1 < n and text[i + 1] == '"' and (i == 0 or not text[i - 1].isalnum())):
            j = i + (2 if c == "L" else 1)
            while j < n and text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        elif text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("".join("\n" if ch == "\n" else " " for ch in text[i:j]))
            i = j
        elif c == "'":
            j = i + 1
            while j < n and text[j] != "'":
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def call_args(text, open_paren):
    """The text between the parenthesis at open_paren and its partner."""
    depth, i = 0, open_paren
    while i < len(text):
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
            if depth == 0:
                return text[open_paren + 1:i]
        elif text[i] == '"':
            i += 1
            while i < len(text) and text[i] != '"':
                i += 2 if text[i] == "\\" else 1
        i += 1
    return text[open_paren + 1:]


def first_arg(args):
    depth, i = 0, 0
    while i < len(args):
        ch = args[i]
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        elif ch == '"':
            i += 1
            while i < len(args) and args[i] != '"':
                i += 2 if args[i] == "\\" else 1
        elif ch == "," and depth == 0:
            return args[:i].strip()
        i += 1
    return args.strip()


def main():
    problems = []
    files = sorted(list(WIN.glob("*.cpp")) + list(WIN.glob("*.h")))
    for path in files:
        raw = path.read_text(encoding="utf-8")
        text = strip_comments(raw)
        rel = path.relative_to(ROOT)

        def where(pos):
            return f"{rel}:{text.count(chr(10), 0, pos) + 1}"

        for m in OWNER_DRAWN.finditer(text):
            problems.append(f"{where(m.start())}: {m.group(1)}: owner-drawn controls are not read by every screen reader; "
                            "use the standard control")

        for name in NAMED_HELPERS:
            for m in re.finditer(r"\b%s\s*\(" % name, text):
                before = text[max(0, m.start() - 6):m.start()]
                if "::" in before:  # the helper's own definition
                    continue
                arg = first_arg(call_args(text, m.end() - 1))
                if not arg or re.fullmatch(r'L""', arg) or arg in ("std::wstring()", "{}"):
                    problems.append(f"{where(m.start())}: {name} with no name: screen readers would say nothing for it")

        for m in re.finditer(r"\bCreateWindowExW\s*\(", text):
            args = call_args(text, m.end() - 1)
            cls = next((c for c in INTERACTIVE_CLASSES if c in args), None)
            if not cls:
                continue
            line_start = text.rfind("\n", 0, m.start()) + 1
            assigned = re.match(r"\s*(?:HWND\s+)?([\w.>-]+)\s*=\s*$", text[line_start:m.start()])
            var = assigned.group(1) if assigned else None
            # the style can be built just before the call ("DWORD style = WS_CHILD | ... | WS_TABSTOP")
            context = text[max(0, m.start() - 400):m.end() + len(args)]
            if "WS_TABSTOP" not in context:
                problems.append(f"{where(m.start())}: {cls} is not a Tab stop: keyboard and screen reader users could not reach it")
            if cls == "WC_BUTTONW":
                continue  # its window text is its name; addButton/addCheck callers are checked above
            after = text[m.end():m.end() + 1500]
            if not var or not re.search(r"setAccName\s*\(\s*%s\s*," % re.escape(var), after):
                problems.append(f"{where(m.start())}: {cls} gets no accessible name (setAccName) after it is made")

    for name, members in RADIO_LISTS.items():
        text = strip_comments((WIN / name).read_text(encoding="utf-8"))
        for member in members:
            if not re.search(r"\b%s\s*=\s*addList\s*\(" % re.escape(member), text):
                problems.append(f"win/{name}: {member} is not a list (addList): the Type of radio, Brand and Model "
                                "choices must be standard lists, as in the first release")
    chooser = strip_comments((WIN / "ui_chooser.cpp").read_text(encoding="utf-8"))
    for m in re.finditer(r"\b(CBN?_\w+)", chooser):
        problems.append(f"win/ui_chooser.cpp: {m.group(1)}: the radio chooser works with lists, not combo boxes")

    if problems:
        print("Screen reader check: PROBLEMS in the Windows source")
        for p in problems:
            print("  " + p)
        return 1
    print(f"Screen reader check: {len(files)} Windows source files ok (standard controls, every control named and a "
          "Tab stop, radio choice in lists)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
