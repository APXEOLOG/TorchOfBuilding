# Ethereal Prisms in a build file

This page describes how a TorchOfBuilding build file stores an Ethereal Prism placed on a talent page. The rest
of the build file is described in [build-format.md](build-format.md); share codes are in
[share-code-format.md](share-code-format.md). The engine reads prisms in `engine/src/load/Talents.cpp`. The
app's Prism dialog (`app/PrismDialog.cpp`) writes them. The roll lists come from `data/json/prisms.json`, which
is scraped from tlidb.

## Where a prism lives

Each talent page may hold one prism, kept in its `prism` object:

```json
"talents": [
  {"board": "Goddess_of_Knowledge", "core": ["Insight"], "nodes": [[0, 2, 3], [2, 0, 3]], "slot": "main"},
  {"board": "Magister", "core": [], "nodes": [...], "slot": "sub"},
  {"board": "Warlord", "core": [], "nodes": [...], "slot": "advanced", "prism": { ... }},
  {"board": "Steel_Vanguard", "core": [], "nodes": [...], "slot": "advanced"}
]
```

The page grid has 7 columns (0-6, left to right) and 5 rows (0-4, top to bottom), the same grid as
`talent_boards.json` and the page's `nodes` (`[column, row, points]`).

Spare prisms that are not placed on a page are kept in the build's top-level `prism_inventory` array, in the same
shape. The inventory is shared by all loadouts; a placed prism belongs to its loadout's talent page.

## Fields

| Field | Read by the engine | Meaning |
|---|---|---|
| `slot` | yes | `[column, row]`: the cell the prism sits in. That cell's own talent is replaced: any points on it in `nodes` are ignored. |
| `area` | yes | `"CxR"`: columns × rows of the prism's area, centred on `slot` (see [Area](#area)). |
| `slot2` | yes | The first random effect, as final text with its numbers filled in. |
| `slot3` | yes | The second random effect (legendary prisms only), as final text. |
| `core_add` | yes | Lines added to the page's core talent. |
| `core_replace` | yes | Lines that replace the page's core talent. |
| `lines` | yes | Extra flat lines, added as they are (older files, uncrafted prisms). |
| `name` | yes, as a label | `"Ethereal Prism"`, or `"Ethereal Prism: <core>"` for a replacement prism. Shown as the lines' source ("Prism: <name>"). |
| `rarity` | no | `"rare"` or `"legendary"`. |
| `base_text`, `base_values` | no | The prism's base effect as tlidb words it, and its rolled numbers. |
| `slot2_text`, `slot2_values`, `slot3_text`, `slot3_values` | no | The effects' templates and rolled numbers, for the app's editor. |
| `amplify` | no | `true` for the "+75% to the effects of Random Affixes" base. The `slot2`/`slot3` text already carries the boosted numbers. |
| `core` | no | For a replacement prism: the core talent it brings, which becomes the page's only core option in the editor. |

The engine reads only the "yes" fields. The app works them out from the others when its Prism dialog is
confirmed, so a tool that writes build files must fill in the engine's fields itself.

## Area

`area` is one of the sizes in `prisms.json`: `2x2`, `2x4`, `3x3`, `3x4`, `4x2`, `4x3`, `7x1`. The area is centred on
the prism's cell. When a side is even, the extra column goes to the right and the extra row goes down. Cells
outside the 7×5 grid are dropped, and the prism's own cell is not part of its area.

For a prism at `[5, 1]` with area `3x4`, the area is columns 4-6 and rows 0-3.

## How the effects count

- **Base effect** (`core_add` / `core_replace`): it applies only while the page has a core talent selected
  (the page's `core` list is not empty).
  - An "addition" base ("Adds an additional effect to the Core Talent ...") writes its lines to `core_add`.
  - A "replacement" base ("Replaces the Core Talent ... with <name>") writes the named core talent's lines to
    `core_replace`. The page's own core talents then add nothing; the replacement stands in for them.
  - The amplify base has no lines of its own; it only sets `amplify`.
- **`slot2`**: `All <Micro|Medium|Legendary Medium> Talent within the area also gain: X`. X is added once per
  point allocated to talents of that type inside the area. Several lines in X are joined by ` | `.
- **`slot3`**:
  - `When activating N Legendary Medium Talent within the area, X`: X is added once at least N Legendary Medium
    talents in the area have points.
  - A core mutation (`<penalty> | Mutated Core Talents no longer replace the original talent, but add the
    following to the Core Talent in the current Talent Panel: [<core>] <effect>`): the penalty, the part before
    ` | `, is added as a line. The named core talent's effect goes into `core_add` (not `core_replace`), so it adds
    to the page's core talent instead of replacing it.
  - Other slot 3 rolls (allocation rules) only matter while editing and add nothing.

## Examples

A legendary prism with the amplify base, on the Warlord page (`data/builds/Mia_Sage.json`):

```json
"prism": {
  "name": "Ethereal Prism",
  "rarity": "legendary",
  "slot": [5, 1],
  "area": "3x4",
  "base_text": "+75% to the effects of Random Affixes on this Prism",
  "base_values": [],
  "amplify": true,
  "slot2": "All Legendary Medium Talent within the area also gain: 10.5% Sealed Mana Compensation",
  "slot2_text": "All Legendary Medium Talent within the area also gain: 10.5% Sealed Mana Compensation",
  "slot2_values": [],
  "slot3": "When activating 2 Legendary Medium Talent within the area, +2 to Max Tenacity Blessing Stacks",
  "slot3_text": "When activating 2 Legendary Medium Talent within the area, +2 to Max Tenacity Blessing Stacks",
  "slot3_values": [],
  "lines": []
}
```

A rare replacement prism, on the Ranger page (`data/builds/Girth_Rosa.json`). The page's `core` is
`["Unmatched Valor"]`:

```json
"prism": {
  "name": "Ethereal Prism: Unmatched Valor",
  "rarity": "rare",
  "slot": [5, 3],
  "base_text": "Replaces the Core Talent on the God of Might/Goddess of Hunting/Goddess of Knowledge/God of War/Goddess of Deception/God of Machines Advanced Talent Panel with Unmatched Valor",
  "base_values": [],
  "core": "Unmatched Valor",
  "core_replace": ["Has 130 point(s) of fixed Fervor Rating"],
  "lines": []
}
```

A legendary replacement prism with a core mutation in slot 3 (`data/builds/Min_Maxed_Gemma2_Chromeshot.json`).
Because of the mutation, the replacement's lines go to `core_add`:

```json
"prism": {
  "name": "Ethereal Prism: Spell Ripple",
  "rarity": "legendary",
  "slot": [3, 1],
  "area": "3x4",
  "base_text": "Replaces the Core Talent on the God of Might/Goddess of Hunting/Goddess of Knowledge/God of War/Goddess of Deception/God of Machines Advanced Talent Panel with Spell Ripple",
  "base_values": [],
  "core_add": ["Main Spell Skills on hit have a 50% chance to spawn a Pulse, dealing True Damage equal to 150% of Hit Damage. Interval: 0.03s"],
  "slot2": "All Micro Talent within the area also gain: +10 Dexterity",
  "slot3": "-8% Defense | Mutated Core Talents no longer replace the original talent, but add the following to the Core Talent in the current Talent Panel: [Spell Ripple] Main Spell Skills on hit have a 50% chance to spawn a Pulse, dealing True Damage equal to 150% of Hit Damage. Interval: 0.03s",
  "lines": []
}
```

(`slot2_text`, `slot2_values`, `slot3_text` and `slot3_values` are left out of the last example for brevity.)
