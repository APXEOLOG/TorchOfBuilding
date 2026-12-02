"""Hero Memory base stat values by rarity and level, from tli-dps-calc's game tables.

tlidb lists one value per base stat (e.g. "+90 Strength"). The game's own table (tli-dps-calc's
data/derived/memories.json, CC0: https://github.com/SheF1k/tli-dps-calc) has every rarity and level:
groups 4031NNR (NN 01-15 the base stat: Origin 1-5, Discipline 6-10, Progress 11-15, in crafting.json's
"Base Stats" order; R the rarity 1 Normal .. 5 Ultimate), and a tier per level, tier = 51 - memory level
(tier 1 is level 50). Checked against the owner's 22 in-game readings (2026-12-02): all match once rounded
to whole numbers (Epic Movement Speed at level 40 is 24.7 in the table, 25 in game).

    python memory_base_stats.py <tli-dps-calc>/data/derived/memories.json

writes data/json/memory_base_stats.json: each base stat's tlidb text -> per rarity, the value at level 1..cap.
"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TYPES = ["Memory of Origin", "Memory of Discipline", "Memory of Progress"]
CAPS = [10, 20, 30, 40, 50]   # level cap per rarity, Normal .. Ultimate


def main(source: str) -> None:
    memories = json.loads(Path(source).read_text(encoding="utf-8"))
    crafting = json.loads((ROOT / "data/json/crafting.json").read_text(encoding="utf-8"))["hero_memories"]
    values = {}
    for memory in memories:
        for tier in memory["tiers"]:
            if str(tier["id"]).startswith("4031") and tier["ranges"]:
                values[(tier["group"], tier["tier"])] = tier["ranges"][0][0]
    out = {"_note": "Hero Memory base stat values: per tlidb base stat text, per rarity (Normal .. Ultimate), the value at "
                    "memory level 1 .. the rarity's cap. From tli-dps-calc's game tables (CC0, "
                    "https://github.com/SheF1k/tli-dps-calc), made by tools/scraper/memory_base_stats.py. The Hero tab "
                    "rounds them to whole numbers, as the game shows them."}
    for t, memory_type in enumerate(TYPES):
        for i, base in enumerate(crafting[memory_type]["Base Stats"]):
            nn = t * 5 + i + 1
            rows = []
            for rarity, cap in enumerate(CAPS):
                group = 4031000 + nn * 10 + rarity + 1
                row = [values.get((group, 51 - level)) for level in range(1, cap + 1)]
                if None in row:
                    sys.exit(f"{base['text']} rarity {rarity}: levels missing from the table")
                rows.append(row)
            out[base["text"]] = rows
    target = ROOT / "data/json/memory_base_stats.json"
    lines = ["{"]
    items = list(out.items())
    for k, (key, value) in enumerate(items):
        comma = "," if k + 1 < len(items) else ""
        if isinstance(value, str):
            lines.append(f"  {json.dumps(key)}: {json.dumps(value, ensure_ascii=False)}{comma}")
            continue
        rows = ",\n".join("    " + json.dumps(row) for row in value)
        lines.append(f"  {json.dumps(key)}: [\n{rows}\n  ]{comma}")
    lines.append("}")
    target.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"wrote {target} ({len(items) - 1} base stats)")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
