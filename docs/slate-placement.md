# Divinity slate placement

How TorchOfBuilding turns a slate's `shape`, `cell`, `rotation` and `flip` into board cells, and how it reads a
slate's position from the game log. Another planner that follows these rules places every slate exactly where
TorchOfBuilding does.

The source is `app/SlateEditor.cpp` (`shapes`, `shapeCells`, `onBoard`, the Nether King functions) and
`app/GameLog.cpp` (`gameShapes`, `importSlates`). The Python at the end is a direct port. It was checked on
2026-12-03 against all 165 placed slates in TorchOfBuilding's saved builds: every one lands on the board with no
overlaps. The same check confirmed that every god-slate shape and direction in the game log maps to one placement.

## The board

- **Grid:** 6 columns × 6 rows. `cell` is `[column, row]`, 0-based; column 0 is the left and row 0 the top, with
  rows growing downward.
- **Usable cells:** rows of 2, 4, 6, 6, 4, 2 cells, centred:

| Row | Usable columns |
|---|---|
| 0 | 2-3 |
| 1 | 1-4 |
| 2 | 0-5 |
| 3 | 0-5 |
| 4 | 1-4 |
| 5 | 2-3 |

## Shapes

Base cells are `(column, row)`, before flip and rotation:

| `shape` | Base cells | Used by |
|---|---|---|
| `L` | (0,0) (0,1) (0,2) (1,2) | god slates |
| `T` | (0,0) (1,0) (2,0) (1,1) | god slates |
| `Box` | (0,0) (1,0) (0,1) (1,1) | god slates (2×2) |
| `S` | (1,0) (2,0) (0,1) (1,1) | god slates; **Z is `S` with `flip: true`** |
| `1x1` | (0,0) | Sparks of Moth Fire, When Sparks Set the Prairie Ablaze |
| `Fallen Starlight` | (0,0) (0,1) | |
| `A Corner of Divinity` | (0,0) (0,1) (1,1) | |
| `Space Rift` | (0,0) … (0,5) | a whole column; always `rotation: 0` |
| `Pedigree of Gods` | (0,0) (1,0) (0,1) (1,1) (2,1) (1,2) (2,2) | |
| `Residence of Stars` | (2,0) (0,1) (1,1) (2,1) (1,2) (2,2) (3,2) (1,3) | |

There is no separate "J" or "Z": a mirrored L is `L` with `flip: true`, and a Z is `S` with `flip: true`.

## From `cell`, `rotation`, `flip` to cells

1. Take the shape's base cells.
2. **If `flip`,** mirror left-right: `(c, r) → (−c, r)`. Flip is applied first.
3. **Rotate `rotation mod 4` times,** a quarter turn clockwise each time on screen (rows grow downward):
   `(c, r) → (−r, c)`.
4. **Normalise:** subtract the smallest column and the smallest row, so the shape's bounding box starts at
   (0, 0).
5. **Add `cell`.** So `cell` is the **top-left corner of the bounding box after flip and rotation**. It is not
   a particular cell of the shape, and it may not be covered by the shape itself (an L flipped is an example).

Examples, cells listed row by row:

| shape | rotation | cell | flip | cells |
|---|---|---|---|---|
| L | 0 | [2,1] | false | (2,1) (2,2) (2,3) (3,3) |
| L | 1 | [2,1] | false | (2,1) (3,1) (4,1) (2,2) |
| L | 0 | [2,1] | true | (3,1) (3,2) (2,3) (3,3), so `cell` (2,1) itself is empty |
| L | 1 | [2,1] | true | (2,1) (2,2) (3,2) (4,2) |
| S | 0 | [1,2] | true | (1,2) (2,2) (2,3) (3,3), a Z |
| T | 2 | [2,3] | false | (3,3) (2,4) (3,4) (4,4), pointing up |

**When a slate counts:** a placed slate counts only if every cell is on the board, it overlaps no slate counted
before it, and its kind is under the board's cap. Otherwise the app marks it `unsettled` and the calculation
leaves it out. A slate with no `cell` is in the inventory.

## Nether King's Divinity (`kind: "netherking"`)

This slate has no shape table. `cell` is the **Source** cell, and the Offspring cells sit at fixed offsets from
it. There is one Offspring per Brand after the first, so 1 Brand covers 1 cell, 2 Brands cover 2 and 3 Brands
cover 3.

| `divinity` | Offspring 1, 2 from the Source (turn 0) | Turn-0 anchor | All 4 anchors |
|---|---|---|---|
| Judgment | (0,−3), (3,−3): 3 up, then 3 right | (1,4) | (1,4) (1,1) (4,1) (4,4) |
| Banishment | (1,−1), (2,−2): up-right twice | (3,5) | (3,5) (0,3) (2,0) (5,2) |
| Contamination | (0,1), (0,−1): below, then above | none | always this vertical strip |

- **Turning:** it is never flipped and never turned by hand. A Source placed on one of its 4 anchor cells takes
  that anchor's turn. The anchors are the turn-0 anchor rotated about the board centre, `(c, r) → (5 − r, c)`
  per turn, and `rotation` is that turn count. A Source anywhere else keeps its previous `rotation`.
- **Offspring cells:** rotate each offset clockwise `rotation` times with `(c, r) → (−r, c)`, then add the Source.

Example: a Judgment Source at (4,4) is anchor turn 3, so its cells are (4,4), (1,4) and (1,1).

## From the game log

The game log's Divinity page gives each slate an `Index`, an item `ShapeId` and a `Direction`.

1. **Anchor:** `column = Index / 10 − 1`, `row = Index % 10 − 1`. Index 11 is (0,0).
2. **Cells:** look up the game shape by `ShapeId / 10`. The last digit is not the shape, except for Residence of
   Stars, which is looked up by its whole id: 2100, and 2101 for its mirror image. The table gives cells around
   the anchor; rotate each `Direction mod 4` times with `(x, y) → (−y, x)` and add the anchor.

| Game shape | Cells around the anchor | Is |
|---|---|---|
| 101 | (0,0) (−1,0) (−1,−1) (0,1) | S |
| 102 | (0,0) (0,1) (1,0) (1,−1) | S mirrored |
| 103 | (0,0) (1,0) (2,0) (0,−1) | L |
| 104 | (0,0) (−1,0) (−2,0) (0,−1) | L mirrored |
| 105 | (0,0) (1,0) (0,1) (1,1) | Box |
| 106 | (0,0) (−1,0) (1,0) (0,1) | T |
| 201 | (0,0) | Sparks of Moth Fire / Prairie |
| 202 | (0,0) (0,−1) | Fallen Starlight |
| 203 | (0,0) (1,0) (0,−1) | A Corner of Divinity |
| 208 | (0,−3) … (0,2) | Space Rift |
| 2100 | (1,−2) (1,−1) (0,−1) (−1,−1) (2,0) (1,0) (0,0) (0,1) | Residence of Stars |
| 2101 | (−1,−2) (−1,−1) (0,−1) (1,−1) (−2,0) (−1,0) (0,0) (0,1) | its mirror image |
| 209 | (−1,−1) (−1,0) (0,−1) (0,0) (0,1) (1,0) (1,1) | Pedigree of Gods |

3. **Find TorchOfBuilding's placement:**
   - `cell` = the smallest column and smallest row of those cells.
   - For each candidate shape (L, T, Box, S for god slates; the named shape otherwise), try `rotation` 0-3 and
     `flip` false/true in that order. The first one whose cells equal the game's cells wins.
   - Several placements can cover the same cells (a Box at any turn, a T flipped), so keep this search order to
     get the same `rotation` and `flip` as TorchOfBuilding.
4. **Nether King:** its item `BaseId` is 394004 Judgment, 394005 Contamination or 394006 Banishment. Its `Index`
   is the Source cell, and its `rotation` is the anchor turn as above.

Example: `Index` 34, `ShapeId` 1030 (an L), `Direction` 1 covers (2,3) (3,3) (2,4) (2,5). That is
`{"shape": "L", "rotation": 2, "flip": true, "cell": [2, 3]}`.

## Reference implementation (Python)

```python
SHAPES = {
    "L": [(0, 0), (0, 1), (0, 2), (1, 2)],
    "T": [(0, 0), (1, 0), (2, 0), (1, 1)],
    "Box": [(0, 0), (1, 0), (0, 1), (1, 1)],
    "S": [(1, 0), (2, 0), (0, 1), (1, 1)],
    "1x1": [(0, 0)],
    "Fallen Starlight": [(0, 0), (0, 1)],
    "A Corner of Divinity": [(0, 0), (0, 1), (1, 1)],
    "Space Rift": [(0, 0), (0, 1), (0, 2), (0, 3), (0, 4), (0, 5)],
    "Pedigree of Gods": [(0, 0), (1, 0), (0, 1), (1, 1), (2, 1), (1, 2), (2, 2)],
    "Residence of Stars": [(2, 0), (0, 1), (1, 1), (2, 1), (1, 2), (2, 2), (3, 2), (1, 3)],
}

def shape_cells(shape, rotation, cell, flip):
    pts = SHAPES[shape]
    if flip:
        pts = [(-c, r) for c, r in pts]                 # mirror left-right first
    for _ in range(rotation % 4):
        pts = [(-r, c) for c, r in pts]                 # then quarter turns clockwise (rows grow downward)
    min_c = min(c for c, _ in pts); min_r = min(r for _, r in pts)
    return [(c - min_c + cell[0], r - min_r + cell[1]) for c, r in pts]

def on_board(c, r):
    if not (0 <= r <= 5 and 0 <= c <= 5): return False
    inset = 2 if r in (0, 5) else 1 if r in (1, 4) else 0
    return inset <= c <= 5 - inset

NK = {"Judgment": ([(0, -3), (3, -3)], (1, 4)), "Banishment": ([(1, -1), (2, -2)], (3, 5)),
      "Contamination": ([(0, 1), (0, -1)], None)}

def turn_offset(p, t):
    for _ in range(t % 4): p = (-p[1], p[0])
    return p

def turn_cell(c, t):                                   # about the board centre
    for _ in range(t % 4): c = (5 - c[1], c[0])
    return c

def nether_king_rotation(divinity, source, current=0):
    anchor = NK[divinity][1]
    if anchor is None: return 0
    for t in range(4):
        if turn_cell(anchor, t) == tuple(source): return t
    return current                                     # not on an anchor: keeps its last turn

def nether_king_cells(divinity, source, rotation, brands):
    offs, anchor = NK[divinity]
    t = rotation if anchor else 0
    out = [tuple(source)]
    for k in range(min(2, brands - 1)):
        o = turn_offset(offs[k], t); out.append((source[0] + o[0], source[1] + o[1]))
    return out

def slate_cells(s):
    if s.get("kind") == "netherking":
        return nether_king_cells(s.get("divinity", "Judgment"), s["cell"], s.get("rotation", 0), len(s.get("branded", [])))
    return shape_cells(s["shape"], s.get("rotation", 0), s["cell"], s.get("flip", False))

# Game log (the Pact page's DivinityInfo): Index -> cell, ShapeId -> cells round the anchor, Direction -> turns
GAME_SHAPES = {
    101: [(0, 0), (-1, 0), (-1, -1), (0, 1)], 102: [(0, 0), (0, 1), (1, 0), (1, -1)],
    103: [(0, 0), (1, 0), (2, 0), (0, -1)], 104: [(0, 0), (-1, 0), (-2, 0), (0, -1)],
    105: [(0, 0), (1, 0), (0, 1), (1, 1)], 106: [(0, 0), (-1, 0), (1, 0), (0, 1)],
    201: [(0, 0)], 202: [(0, 0), (0, -1)], 203: [(0, 0), (1, 0), (0, -1)],
    208: [(0, -3), (0, -2), (0, -1), (0, 0), (0, 1), (0, 2)],
    2100: [(1, -2), (1, -1), (0, -1), (-1, -1), (2, 0), (1, 0), (0, 0), (0, 1)],
    2101: [(-1, -2), (-1, -1), (0, -1), (1, -1), (-2, 0), (-1, 0), (0, 0), (0, 1)],
    209: [(-1, -1), (-1, 0), (0, -1), (0, 0), (0, 1), (1, 0), (1, 1)],
}

def game_cells(index, shape_id, direction):
    col, row = index // 10 - 1, index % 10 - 1
    key = shape_id if shape_id in GAME_SHAPES else shape_id // 10
    out = set()
    for x, y in GAME_SHAPES[key]:
        for _ in range(direction % 4): x, y = -y, x
        out.add((col + x, row + y))
    return out

def from_game(index, shape_id, direction, candidates=("L", "T", "Box", "S")):
    cells = game_cells(index, shape_id, direction)
    corner = (min(c for c, _ in cells), min(r for _, r in cells))
    for sh in candidates:
        for rot in range(4):
            for flip in (False, True):
                if set(shape_cells(sh, rot, corner, flip)) == cells:
                    return {"shape": sh, "rotation": rot, "flip": flip, "cell": list(corner)}
    return None
```
