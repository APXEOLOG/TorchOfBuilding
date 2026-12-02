"""Which skills each support can support, from the game's own rules in tli-dps-calc's tables.

The game gives every skill a set of numeric tags and every support a rule over them: it supports a skill when the
skill has every tag of one of its "needs" groups and every tag of none of its "excludes" groups. These are the game's
files, stricter than the cards' text in places (Control Spell, "Supports Spell Skills", needs a spell that hits or
deals damage over time; Spell Tangle leaves Channeled skills out) and exact where the text is vague ("Supports skills
that hit enemies"). tli-dps-calc's data (CC0, https://github.com/SheF1k/tli-dps-calc) has them: data/derived/
skill-stones.json (each skill's tags and its game item ids, skills.json "id") and data/derived/supports.json (each
support's rule, by skill-stone id).

    python support_rules.py <tli-dps-calc>/data/derived

writes data/json/support_rules.json: {"skills": {name: [tags]}, "supports": {name: {"needs", "excludes"}}}.
GameData::load puts them on the cards ("game_tags", "support_rule"); tob::supportFits reads them first.
"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def main() -> None:
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    derived = Path(sys.argv[1])
    stones = json.loads((derived / "skill-stones.json").read_text(encoding="utf-8"))
    rules = json.loads((derived / "supports.json").read_text(encoding="utf-8"))
    skills = json.loads((ROOT / "data/json/skills.json").read_text(encoding="utf-8"))
    by_item = {int(card["id"]): name for name, card in skills.items() if isinstance(card, dict) and "id" in card}

    stone_of: dict[str, int] = {}
    tags: dict[str, list[int]] = {}
    for stone in stones:
        for item in stone.get("items", []):
            name = by_item.get(item.get("id"))
            if name is None:
                continue
            if name in stone_of and stone_of[name] != stone["id"]:
                print(f"  {name}: in skill stones {stone_of[name]} and {stone['id']}, keeping the first")
                continue
            stone_of[name] = stone["id"]
            tags[name] = sorted(stone["tags"])

    supports = {}
    for name, stone in sorted(stone_of.items()):
        rule = rules.get(str(stone))
        # A rule with no needs groups says nothing the game's check is known to do with; the card's text decides.
        if not rule or not rule.get("needs"):
            continue
        supports[name] = {"needs": rule["needs"], "excludes": rule.get("excludes", [])}

    out = {
        "_source": "tli-dps-calc data/derived (CC0), tools/scraper/support_rules.py",
        "skills": {name: tags[name] for name in sorted(tags)},
        "supports": supports,
    }
    path = ROOT / "data/json/support_rules.json"
    text = json.dumps(out, ensure_ascii=False, separators=(",", ":"))
    # One skill or support per line, so a re-run's diff shows what changed.
    text = text.replace('],"', '],\n"').replace('},"', '},\n"')
    path.write_text(text + "\n", encoding="utf-8")
    missing = sorted(set(by_item.values()) - set(tags))
    print(f"{len(tags)} skills with tags, {len(supports)} support rules -> {path.relative_to(ROOT)}")
    if missing:
        print(f"  {len(missing)} skills not in the tables: {', '.join(missing[:20])}")


if __name__ == "__main__":
    main()
