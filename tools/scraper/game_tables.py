"""Game tables kept for later, from tli-dps-calc's data (CC0, https://github.com/SheF1k/tli-dps-calc).

Nothing reads them yet: their entries are numbers with no names. They are kept so ids met later (in the game log, a
tlidb page or another tool) can be looked up. data/game_tables/README.md says what each holds and what is known.

    python game_tables.py <tli-dps-calc>/data/derived

writes data/game_tables/character_buffs.json and tags.json, one entry per line.
"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TABLES = {"character-buffs.json": "character_buffs.json", "tags.json": "tags.json"}


def main() -> None:
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    derived = Path(sys.argv[1])
    out = ROOT / "data/game_tables"
    out.mkdir(exist_ok=True)
    for source, name in TABLES.items():
        rows = json.loads((derived / source).read_text(encoding="utf-8"))
        lines = ",\n".join(json.dumps(row, ensure_ascii=False, separators=(",", ":")) for row in rows)
        (out / name).write_text("[\n" + lines + "\n]\n", encoding="utf-8")
        print(f"{len(rows)} entries -> {(out / name).relative_to(ROOT)}")


if __name__ == "__main__":
    main()
