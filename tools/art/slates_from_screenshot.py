"""Sharper slate pictures cut from an in-game screenshot of the Divinity Slate board.

tlidb's slate pictures are 112x160 icons (about 28 px a tile), which look soft on the planner's board. A
screenshot of the board has each tile at 100+ px. This cuts the slates listed below out of one screenshot and
saves each in tlidb's format (the slate's tiles on a transparent background) as data/icons/slates_hd/<the tlidb
file name>.png; the app prefers those files over tlidb's. Game art: data/icons is kept out of git.

    python tools/art/slates_from_screenshot.py <screenshot> --origin X Y --pitch P <slate>=<cells> ...

<cells> are the slate's board cells as col,row pairs (0-5 from the board's top-left), and <slate> is the tlidb
picture file it replaces (without .png), e.g.
    UI_MI_TalantNG_Gold_ZZ1_0_Icon_112=3,3:4,3:2,4:3,4:4,4:2,5:3,5
"""

import argparse
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "data" / "icons" / "slates_hd"
INSET = (4 / 146, 2 / 146, 13 / 146, 7 / 146)   # left, top, right, bottom, as parts of a cell


def cut(shot: Image.Image, origin, pitch: float, cells: list[tuple[int, int]], trim: float = 0) -> Image.Image:
    cols = [c for c, _ in cells]
    rows = [r for _, r in cells]
    c0, r0 = min(cols), min(rows)
    w, h = max(cols) - c0 + 1, max(rows) - r0 + 1
    # The game draws each slate as one piece set in from its cells, leaving a dark gap round it: measured on a
    # 3120x1440 screenshot as INSET of the cell size from the left, top, right and bottom grid lines.
    # `trim` cuts further in, past a highlight frame the game draws round slates in some views.
    left, top, right, bottom = (v * pitch + trim for v in INSET)
    box = (round(origin[0] + c0 * pitch + left), round(origin[1] + r0 * pitch + top),
           round(origin[0] + (c0 + w) * pitch - right), round(origin[1] + (r0 + h) * pitch - bottom))
    piece = shot.crop(box).convert("RGBA")
    # Cells that are not the slate's (the corners of an L, say) become transparent, so the app finds the tiles
    # as it does in tlidb's pictures.
    # Inside edges (an L's notch) are set in from the grid as the outer ones are, frame and all: a pixel is kept
    # when its cell is the slate's and it is far enough from each side that borders a cell that is not.
    own = set(cells)
    px = piece.load()
    for y in range(piece.height):
        for x in range(piece.width):
            sx, sy = (box[0] + x - origin[0]) / pitch, (box[1] + y - origin[1]) / pitch
            c, r = int(sx), int(sy)
            fx, fy = (sx - c) * pitch, (sy - r) * pitch   # px into the cell
            keep = (c, r) in own and \
                ((c - 1, r) in own or fx >= left) and ((c + 1, r) in own or fx <= pitch - right) and \
                ((c, r - 1) in own or fy >= top) and ((c, r + 1) in own or fy <= pitch - bottom) and \
                not any((c + dc, r + dr) not in own and (fx < left if dc < 0 else fx > pitch - right) and
                        (fy < top if dr < 0 else fy > pitch - bottom) for dc in (-1, 1) for dr in (-1, 1))
            if not keep:
                rr, g, b, _ = px[x, y]
                px[x, y] = (rr, g, b, 0)
    return piece


# God slate pictures by shape, as tlidb names them, with their tiles (col, row): see slateImage() in the app.
GOD_SHAPES = {
    "Z1": [(0, 0), (0, 1), (1, 1), (1, 2)],
    "Z2": [(1, 0), (1, 1), (0, 1), (0, 2)],
    "L1": [(0, 0), (0, 1), (1, 1), (2, 1)],
    "L2": [(2, 0), (0, 1), (1, 1), (2, 1)],
    "O1": [(0, 0), (1, 0), (0, 1), (1, 1)],
    "T1": [(0, 0), (1, 0), (2, 0), (1, 1)],
}


def compose(piece: Image.Image, cells: list[tuple[int, int]], shape: list[tuple[int, int]]) -> Image.Image:
    """A god slate in another shape, from the tiles of one cut from the screenshot: each tile is a cell of the
    god's nebula with its emblem, laid on the new shape's cells in turn."""
    cols = [c for c, _ in cells]
    rows = [r for _, r in cells]
    c0, r0 = min(cols), min(rows)
    w, h = max(cols) - c0 + 1, max(rows) - r0 + 1
    tw, th = piece.width / w, piece.height / h
    # Each tile a little inside its cell, stretched back to size, so no edge of the original slate (or its
    # frame) lands inside the new one.
    m = 0.06
    tiles = []
    for c, r in cells:
        tile = piece.crop((round((c - c0 + m) * tw), round((r - r0 + m) * th), round((c - c0 + 1 - m) * tw),
                           round((r - r0 + 1 - m) * th)))
        # Past the trimmed edges: shrink the tile from each side that still has a see-through pixel (a corner the
        # frame trim cleared), so the reused tile is solid art.
        alpha = tile.getchannel("A")
        x0, y0, x1, y1 = 0, 0, tile.width, tile.height
        while x1 - x0 > tile.width // 2 and y1 - y0 > tile.height // 2:
            edges = {"l": [alpha.getpixel((x0, y)) for y in range(y0, y1)], "r": [alpha.getpixel((x1 - 1, y)) for y in range(y0, y1)],
                     "t": [alpha.getpixel((x, y0)) for x in range(x0, x1)], "b": [alpha.getpixel((x, y1 - 1)) for x in range(x0, x1)]}
            open_ = [side for side, values in edges.items() if min(values) < 250]
            if not open_:
                break
            x0, x1 = x0 + ("l" in open_), x1 - ("r" in open_)
            y0, y1 = y0 + ("t" in open_), y1 - ("b" in open_)
        tiles.append(tile.crop((x0, y0, x1, y1)).resize((round(tw), round(th)), Image.LANCZOS))
    size = (max(c for c, _ in shape) + 1, max(r for _, r in shape) + 1)
    out = Image.new("RGBA", (round(size[0] * tw), round(size[1] * th)), (0, 0, 0, 0))
    for k, (c, r) in enumerate(shape):
        out.paste(tiles[k % len(tiles)], (round(c * tw), round(r * th)))
    return out


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("screenshot")
    ap.add_argument("--origin", type=float, nargs=2, required=True, help="the board's top-left corner (px)")
    ap.add_argument("--pitch", type=float, required=True, help="one cell's size (px)")
    ap.add_argument("--trim", type=float, default=0, help="px more to cut off each edge (a highlight frame)")
    ap.add_argument("slates", nargs="+", help="<tlidb file name>=<col,row:col,row:...>")
    args = ap.parse_args()
    shot = Image.open(args.screenshot).convert("RGB")
    OUT.mkdir(parents=True, exist_ok=True)
    cut_now = {spec.split("=")[0] for spec in args.slates}
    for spec in args.slates:
        name, cells = spec.split("=")
        cells = [tuple(int(v) for v in pair.split(",")) for pair in cells.split(":")]
        piece = cut(shot, args.origin, args.pitch, cells, args.trim)
        piece.save(OUT / f"{name}.png")
        print(f"  {name}: {len(cells)} cells")
        # A god slate's other shapes, from its tiles, where no screenshot has them (a cut always wins).
        if name.startswith("UI_TalantNG_"):
            for code, shape in GOD_SHAPES.items():
                other = name.replace(name.split("_")[2], code, 1)
                if other not in cut_now and not (OUT / f"{other}.png").exists():
                    compose(piece, cells, shape).save(OUT / f"{other}.png")
                    print(f"    {other}: from its tiles")


if __name__ == "__main__":
    main()
