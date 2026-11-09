"""Function-size ratchet: no function may grow past 400 lines, and the ones already past it may only shrink.

MSVC's optimizer is superlinear in a function's size (calculateOnce once took 207 s to compile in Release), so a
function that keeps growing slows every build. This lists every function over the limit in the engine, the app and the
coverage tool, and compares them with tools/function_budget.txt: the offenders of 2026-11-09 at their sizes.

    python tools/function_sizes.py             check (the quick check runs this): fails when a listed function grew
                                               or another one crossed the limit; never writes
    python tools/function_sizes.py --tighten   also lowers the budget to sizes that shrank and drops functions that
                                               fell under the limit or are gone (tools\\check.ps1 -Full, before a commit)
    python tools/function_sizes.py --list [N]  every function over N lines (default 400), largest first

A function's size is its lines from the first line of its declaration to its closing brace, lambdas and blocks inside
it included. Initializers at namespace or class scope (a table of rules, a lambda kept in a variable) count as
functions: the compiler builds each into one. Brace counting that skips comments, string and character literals and
preprocessor lines; good enough for this code, not a C++ parser.
"""

from __future__ import annotations

import bisect
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUDGET = ROOT / "tools" / "function_budget.txt"
DIRS = ["engine/src", "engine/include", "app", "tools/coverage"]
SUFFIXES = {".cpp", ".cc", ".cxx", ".h", ".hpp"}
LIMIT = 400

# What to step over: comments, preprocessor lines, raw strings, strings and characters (not digit separators: 1'000).
_SKIP = (r"//[^\n]*|/\*.*?\*/|^[ \t]*\#(?:\\\n|[^\n])*"
         r"|(?<![\w])(?:u8|[uUL])?R\"([^()\\\s]{0,16})\(.*?\)\1\""
         r"|\"(?:\\.|[^\"\\\n])*\"|(?<![\w'])'(?:\\.|[^'\\\n])+'")
# Inside a function only its braces matter; at namespace or class scope parentheses and semicolons tell a function's
# head from a declaration.
_IN_BODY = re.compile(_SKIP + r"|[{}]", re.S | re.M)
_AT_SCOPE = re.compile(_SKIP + r"|[{}()\[\];]", re.S | re.M)
_COMMENTS = re.compile(r"//[^\n]*|/\*.*?\*/|^[ \t]*\#(?:\\\n|[^\n])*", re.S | re.M)
_STRINGS = re.compile(r"(?<![\w])(?:u8|[uUL])?R\"([^()\\\s]{0,16})\(.*?\)\1\"|\"(?:\\.|[^\"\\\n])*\"", re.S)
# An access label or a Qt class macro ends the declaration before it.
_LABEL = re.compile(r"\b(?:(?:public|private|protected)(?:\s+(?:slots|Q_SLOTS))?|signals|Q_SIGNALS)\s*:(?!:)"
                    r"|\bQ_(?:OBJECT|GADGET)\b")
_NAMESPACE = re.compile(r"^(?:inline\s+)?namespace\b|^extern\s*\"\"")
_CLASS = re.compile(r"^(?:typedef\s+)?(?:class|struct|union|enum)\b")
_CLASS_NAME = re.compile(r"^(?:typedef\s+)?(?:class|struct|union)\s+(?:\w+\s+)*?(\w+)\s*(?:final\s*)?(?::(?!:)|$)")
_NAME = re.compile(r"((?:[A-Za-z_]\w*\s*(?:<[^<>]*>)?\s*::\s*)*~?[A-Za-z_]\w*)\s*$")
_OPERATOR = re.compile(r"((?:[A-Za-z_]\w*\s*::\s*)*operator\s*(?:\(\s*\)|[^\s(]+))\s*\(")
_LAST_IDENT = re.compile(r"([A-Za-z_]\w*)\s*(?:\[[^\]]*\]\s*)*$")
_NOT_NAMES = {"decltype", "alignas", "__declspec", "noexcept", "requires", "sizeof", "alignof", "static_assert",
              "void", "bool", "char", "int", "long", "short", "float", "double", "auto", "const", "unsigned", "signed"}


def _top_level(head: str):
    """(index, char) of the characters outside parentheses, brackets and braces."""
    depth = 0
    for i, c in enumerate(head):
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif depth == 0:
            yield i, c


def _strip_prefix(head: str) -> str:
    """Drops a leading template<...> (nested brackets included) and [[attributes]]."""
    while True:
        head = head.lstrip()
        if head.startswith("[["):
            end = head.find("]]")
            head = head[end + 2:] if end >= 0 else ""
            continue
        m = re.match(r"template\s*<", head)
        if not m:
            return head
        depth, i = 1, m.end()
        while i < len(head) and depth:
            depth += {"<": 1, ">": -1}.get(head[i], 0)
            i += 1
        head = head[i:]


def _assignment(head: str) -> int:
    """Index of a top-level '=' that starts an initializer, or -1 (operator=, ==, <= and the like are not)."""
    for i, c in _top_level(head):
        if c != "=":
            continue
        before, after = head[i - 1:i], head[i + 1:i + 2]
        if (before and before in "=!<>+-*/%&|^") or after == "=" or re.search(r"\boperator\s*$", head[:i]):
            continue
        return i
    return -1


def _ctor_colon(head: str) -> int:
    """Index of a constructor's ': member(...)' colon (one colon right after the parameter list), or -1."""
    for i, c in _top_level(head):
        if (c == ":" and head[i + 1:i + 2] != ":" and head[i - 1:i] != ":"
                and re.search(r"\)\s*(?:noexcept\s*)?$", head[:i])):
            return i
    return -1


def _function_name(head: str) -> str:
    """The name before the parameter list."""
    cut = _ctor_colon(head)
    if cut >= 0:
        head = head[:cut]
    op = _OPERATOR.search(head)
    if op:
        return re.sub(r"\s+", "", op.group(1))
    names, depth, angle = [], 0, 0
    for i, c in enumerate(head):
        if c in "([{":
            if c == "(" and depth == 0 and angle == 0:
                m = _NAME.search(head[:i])
                if m and m.group(1).split("::")[-1].strip().lstrip("~") not in _NOT_NAMES:
                    names.append(re.sub(r"\s+", "", m.group(1)))
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif depth == 0 and c == "<":
            angle += 1
        elif depth == 0 and c == ">" and head[i - 1:i] != "-":
            angle = max(0, angle - 1)
    # A macro before the declaration (Q_DECLARE_METATYPE(X) void f()) is no name.
    plain = [n for n in names if not re.fullmatch(r"[A-Z][A-Z0-9_]{2,}", n.split("::")[-1])]
    return (plain or names or ["?"])[0]


class _Block:
    __slots__ = ("kind", "name", "start", "in_head")

    def __init__(self, kind: str, name: str = "", start: int = 0, in_head: bool = False):
        self.kind = kind          # "scope" (the file, a namespace, a class), "func", "init" or "inner"
        self.name = name          # a class's name, or the function's
        self.start = start        # offset of the declaration's first character
        self.in_head = in_head    # braces inside a declaration (a default argument, a member's {}): it goes on after


def functions(src: str, path: str = ""):
    """(name, first line, last line) of every function and initializer at namespace or class scope."""
    newlines = [m.start() for m in re.finditer("\n", src)]

    def line_of(pos: int) -> int:
        return bisect.bisect_left(newlines, pos) + 1

    stack = [_Block("scope")]
    head_start, parens, pos = 0, 0, 0
    while True:
        at_scope = stack[-1].kind == "scope"
        m = (_AT_SCOPE if at_scope else _IN_BODY).search(src, pos)
        if not m:
            break
        pos = m.end()
        tok = m.group(0)
        if len(tok) != 1 or tok not in "{}()[];":
            continue  # a comment, literal or preprocessor line
        if not at_scope:
            if tok == "{":
                stack.append(_Block("inner"))
                continue
            block = stack.pop()
            if block.kind in ("func", "init"):
                yield block.name, line_of(block.start), line_of(m.start())
            if not block.in_head:
                head_start, parens = pos, 0
            continue
        if tok in "([":
            parens += 1
        elif tok in ")]":
            parens -= 1
        elif tok == ";":
            if parens <= 0:
                head_start, parens = pos, 0
        elif tok == "}":
            if len(stack) > 1:
                stack.pop()
            head_start, parens = pos, 0
        else:  # "{" at namespace or class scope: what does it open?
            raw = _COMMENTS.sub(lambda c: " " * len(c.group(0)), src[head_start:m.start()])
            labels = list(_LABEL.finditer(raw))
            skip = labels[-1].end() if labels else 0
            first = head_start + skip + (len(raw) - skip - len(raw[skip:].lstrip()))
            head = _strip_prefix(" ".join(_STRINGS.sub('""', raw[skip:]).split()))
            if parens > 0 or (_ctor_colon(head) >= 0 and re.search(r"[\w>]$", head)):
                stack.append(_Block("inner", in_head=True))
                continue
            if _NAMESPACE.search(head):
                stack.append(_Block("scope"))
            elif _CLASS.search(head) and "(" not in re.sub(r"<[^<>]*>", "", head):
                cm = _CLASS_NAME.search(head)
                stack.append(_Block("scope", cm.group(1) if cm else ""))
            else:
                eq = _assignment(head)
                if eq < 0 and "(" in head:
                    kind, name = "func", _function_name(head)
                else:
                    im = _LAST_IDENT.search(head[:eq] if eq >= 0 else head)
                    kind, name = "init", im.group(1) if im else "?"
                owner = next((b.name for b in reversed(stack) if b.kind == "scope" and b.name), "")
                if owner and "::" not in name:
                    name = owner + "::" + name
                stack.append(_Block(kind, name, first))
            head_start, parens = pos, 0
    if len(stack) != 1:
        print(f"note  {path}: braces do not balance ({len(stack) - 1} left open); its sizes may be off",
              file=sys.stderr)


def measure(limit: int = LIMIT) -> dict[str, int]:
    """{"file  name": lines} of every function over the limit (a name repeated in one file gets #2, #3...)."""
    sizes: dict[str, int] = {}
    for d in DIRS:
        for path in sorted((ROOT / d).rglob("*")):
            if path.suffix not in SUFFIXES or not path.is_file():
                continue
            rel = path.relative_to(ROOT).as_posix()
            seen: dict[str, int] = {}
            for name, first, last in functions(path.read_text(encoding="utf-8", errors="replace"), rel):
                seen[name] = seen.get(name, 0) + 1
                if last - first + 1 > limit:
                    sizes[f"{rel}  {name}" + (f"#{seen[name]}" if seen[name] > 1 else "")] = last - first + 1
    return sizes


HEADER = """\
# Functions over 400 lines, counted by tools/function_sizes.py (MSVC's optimizer is superlinear in a function's size).
# The quick check fails when one of these grows or another function crosses 400 lines, so new code goes in new
# functions. They may only shrink: tools\\check.ps1 -Full lowers a size here when its function shrank and drops one
# that fell under 400 (commit this file with the change). Renamed one? Rename it here. Raising a size is the owner's say.
# lines  file  function
"""


def read_budget() -> dict[str, int]:
    budget: dict[str, int] = {}
    for line in BUDGET.read_text(encoding="utf-8").splitlines():
        if line.strip() and not line.lstrip().startswith("#"):
            size, rel, name = line.split(maxsplit=2)
            budget[f"{rel}  {name.strip()}"] = int(size.replace(",", ""))
    return budget


def write_budget(budget: dict[str, int]) -> None:
    rows = [(k.split("  ", 1), v) for k, v in budget.items()]
    rows.sort(key=lambda r: (r[0][0], -r[1]))
    width = max((len(rel) for (rel, _), _ in rows), default=0)
    body = "".join(f"{size:>5}  {rel:<{width}}  {name}\n" for (rel, name), size in rows)
    BUDGET.write_text(HEADER + body, encoding="utf-8", newline="\n")


def main(argv: list[str]) -> int:
    if argv[:1] == ["--list"]:
        for key, size in sorted(measure(int(argv[1]) if len(argv) > 1 else LIMIT).items(), key=lambda kv: -kv[1]):
            rel, name = key.split("  ", 1)
            print(f"{size:>6}  {rel}  {name}")
        return 0
    sizes, budget = measure(), read_budget()
    failures, shrank = [], []
    for key, size in sorted(sizes.items()):
        rel, name = key.split("  ", 1)
        allowed = budget.get(key)
        if allowed is None:
            failures.append(f"FAIL  {rel}: {name} is {size:,} lines, over the {LIMIT}-line limit. Cut it into "
                            f"smaller functions (renamed a listed one? rename it in tools/function_budget.txt).")
        elif size > allowed:
            failures.append(f"FAIL  {rel}: {name} grew to {size:,} lines (budget {allowed:,}). Put new code in new "
                            f"functions, or move code out of it first: the budget only shrinks.")
    for key, allowed in sorted(budget.items()):
        size = sizes.get(key)
        if size is None or size < allowed:
            rel, name = key.split("  ", 1)
            shrank.append(f"{name} {allowed:,} -> " + (f"{size:,}" if size else f"under {LIMIT} or gone"))
    for line in failures:
        print(line)
    if shrank and not failures:
        if "--tighten" in argv:
            write_budget({k: v for k, v in sizes.items() if k in budget})
            print("function budget tightened (commit tools/function_budget.txt): " + "; ".join(shrank))
        else:
            print("shrank (tools\\check.ps1 -Full lowers their budget): " + "; ".join(shrank))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
