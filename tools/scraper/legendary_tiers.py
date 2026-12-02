"""Lower tiers of legendary lines, from tli-dps-calc's game tables.

A legendary line's game id is its line id (legendaries.json "id") * 10 + its tier: 0 corroded, 1 the normal line
tlidb shows, 2 and 3 the lower versions lower-level legendaries roll (owner, 2026-11-04: a tier 2 Cry of Divinity
gives 4 Command, not 8; Iris's Lv. 35 Interlocking Soul rolled +82% Minion Damage, inside tier 2's 60-90). tlidb
has only tiers 0 and 1. tli-dps-calc's data (CC0, https://github.com/SheF1k/tli-dps-calc) has every tier's numbers
but no text: data/derived/legendaries.json lists each line's tier ids, data/derived/affixes*.json their ranges.

Each lower tier's text is the normal line's with its numbers swapped: every number in the normal text is matched to
the range of the normal tier that holds it, and takes that range's place in the lower tier. A line whose numbers do
not all match one range is reported and left out (OWNER_TEXTS gives it by hand).

    python legendary_tiers.py <tli-dps-calc>/data/derived

writes data/json/legendary_tiers.json: line id -> [tier 2 text, tier 3 text, ...].
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# Lower tiers the swap cannot write, from the owner: Cry of Divinity's tier 2 is another stat (its Command is not in
# the table's ranges): 4 Command (owner, 2026-11-04) for 2 s (the table).
OWNER_TEXTS = {
    5253195: ["Gains 4 Command every second for 2 s when Minions land a Critical Strike"],
}

# A number in a line: a rolled range "(a–b)", or a plain number with its sign.
NUMBER = re.compile(r"\((-?\d+(?:\.\d+)?)–(-?\d+(?:\.\d+)?)\)|([+-]?)(\d+(?:\.\d+)?)")


def fmt(x: float) -> str:
    return str(int(x)) if float(x).is_integer() else f"{x:g}"


def swap(text: str, normal: list, lower: list) -> str | None:
    """The text with each number of the normal tier's ranges replaced by the lower tier's; None when one is unclear."""
    out, last = [], 0
    for m in NUMBER.finditer(text):
        if m.group(1) is not None:
            value, sign = (float(m.group(1)), float(m.group(2))), ""
        else:
            # A digit run inside a word or after "Lv." still counts; a hyphen between two numbers ("5 - 7") is not a sign.
            sign = m.group(3)
            before = text[: m.start()]
            if sign == "-" and before.endswith(" ") is False and before and before[-1].isalnum():
                sign = ""
            v = float(m.group(4)) * (-1 if sign == "-" else 1)
            value = (v, v)
        hits = {i for i, r in enumerate(normal) if (float(r[0]), float(r[1])) == value}
        targets = {tuple(lower[i]) for i in hits}
        if len(targets) != 1:
            if not hits:
                # A number no range holds stays (e.g. "1 stack"); only when the lower tier changes none of them is the
                # line unclear, checked by the caller.
                continue
            return None
        lo, hi = next(iter(targets))
        prefix = text[last : m.start()]
        if m.group(1) is not None and lo < 0 and prefix.endswith("+"):
            prefix = prefix[:-1]   # "+(5–10)%" whose lower tier is negative: "(-15–-10)%", as the game writes ranges
        out.append(prefix)
        if m.group(1) is not None or lo != hi:
            body = f"({fmt(lo)}–{fmt(hi)})" if lo != hi else fmt(lo)
            out.append(body if m.group(1) is not None or not sign else (sign if sign == "+" and lo >= 0 else "") + body)
        else:
            if sign:
                out.append(("+" if lo >= 0 else "-") + fmt(abs(lo)))
            else:
                out.append(fmt(lo))
        last = m.end()
    out.append(text[last:])
    return "".join(out)


def main(derived: str) -> None:
    d = Path(derived)
    affixes = {a["id"]: a for f in ("affixes.json", "affixes-2.json") for a in json.loads((d / f).read_text(encoding="utf-8"))}
    theirs = json.loads((d / "legendaries.json").read_text(encoding="utf-8"))
    ours = json.loads((ROOT / "data/json/legendaries.json").read_text(encoding="utf-8"))
    texts = {}
    for leg in ours.values():
        for line in leg.get("lines", []):
            texts.setdefault(line["id"], (leg["name"], line["text"]))
    names = {int(k): v["name"] for k, v in
             json.loads((ROOT / "data/json/item_ids.json").read_text(encoding="utf-8"))["legendaries"].items()}
    tiers, owners = {}, {}
    for leg in theirs:
        for line in leg["lines"]:
            for option in line:
                tiers.setdefault(option["group"], set()).update(option["tiers"])
                owners.setdefault(option["group"], leg["id"])
    out, skipped = {}, []
    for group, ids in sorted(tiers.items()):
        lower = sorted(t for t in ids if t % 10 >= 2)
        if not lower or group not in texts:
            # Lines of legendaries we know that are not fixed lines (Pentagram Astrolabe's random lines) are reported;
            # the rest are not legendaries tlidb lists.
            if lower and group not in texts and owners.get(group) in names:
                skipped.append(f"{group} {names[owners[group]]}: not a fixed line in legendaries.json")
            continue
        name, text = texts[group]
        if group in OWNER_TEXTS:
            out[str(group)] = OWNER_TEXTS[group]
            continue
        normal = affixes.get(group * 10 + 1, {}).get("ranges")
        result = []
        for t in lower:
            ranges = affixes.get(t, {}).get("ranges")
            line = swap(text, normal, ranges) if normal and ranges and len(ranges) == len(normal) else None
            if line is None or (line == text and ranges != normal):
                skipped.append(f"{group} {name}: tier {t % 10} of \"{text}\" (normal {normal}, tier {ranges})")
                break
            result.append(line)
        else:
            out[str(group)] = result
    target = ROOT / "data/json/legendary_tiers.json"
    note = ("Lower tiers of legendary lines that tlidb leaves out: line id (legendaries.json) -> [tier 2 text, tier 3 "
            "text]. Tier 1 is the line's normal text, tier 0 its corroded one. Made by tools/scraper/legendary_tiers.py "
            "from tli-dps-calc's game tables (CC0, https://github.com/SheF1k/tli-dps-calc), text from the normal line.")
    body = ",\n".join(f"  {json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}" for k, v in out.items())
    target.write_text("{\n  \"_note\": " + json.dumps(note) + ",\n" + body + "\n}\n", encoding="utf-8")
    print(f"wrote {target} ({len(out)} lines)")
    for s in skipped:
        print("skipped", s)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
