"""Lower tiers of crafted gear affixes that tlidb lacks, from tli-dps-calc's game tables.

tlidb lists each gear type's affixes down to tier 7 at most, often less (a Scepter's Max Mana stops at tier 6). The
game rolls more: a Scepter's Intelligence has tiers 0-12. A crafted affix's game id is its family * 100 + its tier
(80 is "0+"), as the game log writes it. tli-dps-calc's data (CC0, https://github.com/SheF1k/tli-dps-calc) has every
tier's numbers but no text: data/derived/affix-pools.json lists each gear type's families with their tier ids,
data/derived/affixes*.json their ranges, data/derived/item-bases.json which gear type a pool is for (through the
bases, matched to item_ids.json "bases").

Its pools also hold affixes that cannot be crafted (owner, 2026-12-03: a Scepter's Dexterity and Intelligence), so
only families tlidb lists for that gear type are taken, and only their tiers tlidb lacks. Each one's text is tlidb's
tier 0 text with its numbers swapped (legendary_tiers.swap). The game's tiers past 7 do not all keep falling
(Intelligence 7-12: 15-18, 12-14, 10-11, 13-16, 9-12, 5-8); they are kept as the game numbers them. No table gives
their item level (ASSUMED): a tier tlidb has elsewhere takes that tier's usual level in tlidb (T1 86, ..., T6 40, T7
1), the tiers past 7 level 1, so the Crafter offers them on every item. The game's crafting board ranges stop at T7
(owner's screenshot, 2026-10-31: "+(28-180) Max Mana", T7 to T1), so the tiers past 7 carry "crafted": false: the
affix rows and the game-log import take them, the board leaves them out.

    python affix_tiers.py <tli-dps-calc>/data/derived

writes data/json/affix_tiers.json: gear type -> {"prefixes": [...], "suffixes": [...]}, rows as gear_types.json has
them ({family, tier, text, level, weight, library}).
"""
import json
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from legendary_tiers import swap  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]


def main() -> None:
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    derived = Path(sys.argv[1])
    affixes = {}
    for name in ("affixes.json", "affixes-2.json"):
        for row in json.loads((derived / name).read_text(encoding="utf-8")):
            affixes[row["id"]] = row
    pools = json.loads((derived / "affix-pools.json").read_text(encoding="utf-8"))
    bases = json.loads((derived / "item-bases.json").read_text(encoding="utf-8"))
    gear = json.loads((ROOT / "data/json/gear_types.json").read_text(encoding="utf-8"))
    our_bases = json.loads((ROOT / "data/json/item_ids.json").read_text(encoding="utf-8"))["bases"]

    # A pool's gear type: the type of the bases that share its type ids.
    pool_type: dict[tuple, set] = {}
    for base in bases:
        ours = our_bases.get(str(base["id"]))
        if ours and ours.get("type") in gear:
            pool_type.setdefault(tuple(base["types"][:4]), set()).add(ours["type"])

    # Each tier's usual item level in tlidb's tables (the most common one).
    levels: dict[str, Counter] = {}
    for rows in gear.values():
        for side in ("prefixes", "suffixes"):
            for r in rows.get(side, []):
                levels.setdefault(r["tier"], Counter())[r["level"]] += 1
    usual = {tier: c.most_common(1)[0][0] for tier, c in levels.items()}

    out: dict[str, dict] = {}
    added = unclear = 0
    for pool in pools:
        types = pool_type.get(tuple(pool["types"]), set())
        if len(types) != 1:
            if types:
                print(f"  pool {pool['types']}: bases of {sorted(types)}, left out")
            continue
        gear_type = next(iter(types))
        for side in ("prefixes", "suffixes"):
            rows = gear[gear_type].get(side, [])
            for entry in pool["entries"]:
                family = entry["group"]
                have = {r["tier"]: r for r in rows if r["family"] == family}
                top = have.get("0")
                normal = affixes.get(family * 100)
                if not top or not normal or not normal.get("ranges"):
                    continue
                for tier_id in entry["tiers"]:
                    digit = tier_id % 100
                    tier = "0+" if digit == 80 else str(digit)
                    lower = affixes.get(tier_id)
                    if tier in have or not lower or not lower.get("ranges"):
                        continue
                    if len(lower["ranges"]) != len(normal["ranges"]):
                        unclear += 1
                        continue
                    text = swap(top["text"], normal["ranges"], lower["ranges"])
                    if text is None or text == top["text"]:
                        unclear += 1
                        continue
                    out.setdefault(gear_type, {}).setdefault(side, []).append(
                        {"family": family, "tier": tier, "text": text, "level": usual.get(tier, 1), "weight": 0,
                         "library": top.get("library", "")})
                    if tier != "0+" and int(tier) > 7:
                        out[gear_type][side][-1]["crafted"] = False
                    added += 1

    for parts in out.values():
        for rows in parts.values():
            rows.sort(key=lambda r: (r["family"], int(r["tier"]) if r["tier"] != "0+" else -1))
    path = ROOT / "data/json/affix_tiers.json"
    path.write_text(json.dumps(out, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
    print(f"{added} tiers on {len(out)} gear types -> {path.relative_to(ROOT)} ({unclear} left out: numbers unclear)")


if __name__ == "__main__":
    main()
