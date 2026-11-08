"""The slates' moving nebulae, from screen recordings of the game's slate board.

How the game draws a slate (from the owner's recordings, 2026-11-08): each look (a god, or a named slate) has one
moving nebula, a fixed size, centred on the slate's bounding box, upright (never turned, flipped or stretched with the
slate), and every slate of that look shows the same picture at the same moment. The nebula flows and churns (it changes
shape within half a second), so it is kept as a film: FPS frames a second. The emblem is drawn over it (the game
brightens what is under it; the app draws its own, see emblemPath() in app/SlateEditor.cpp).

Best recorded with the board full of one god's slates: every slate shows the same picture with its emblems and cell
lines in different places, so each spot of the picture is taken from the slates that show it clean. A recording of one
slate works too; what it does not show is painted in from what it does.

For each recording this:
  1. finds the cells by their emblems, then every cell that moves (the board's empty cells are still);
  2. groups them into slates by the dark gaps between slates;
  3. for each frame, maps every slate into the look's picture (EXTENT cells square around its centre) and averages
     what they show, leaving out emblems, outlines, the lines between cells and anything past the recording's edge;
  4. paints in what no slate showed;
  5. makes a loop: the recording does not repeat, so its last CROSS seconds are crossfaded into its first;
  6. saves the frames as JPEGs one after another in data/icons/slates_hd/loop_<look>.bin, and what the app needs to
     play them in data/icons/slates_hd/slate_loops.json.

Game art: data/icons is kept out of git.

    python tools/art/slate_loops_from_clips.py "<look>=<recording.mp4>[#c,r;c,r...]" ...

With "#", only the slates given are used, each as its cells joined by "+" (column,row from the recording's top-left
slate cell; the full board's own numbering when it is all in sight): for a board of mixed slates, or slates the
grouping cannot tell apart (Judgment's moving chains run in the gaps). Nether King looks have no emblem.

Looks: a god's name ("Goddess of Knowledge", "God of Might", ...), "When Sparks Set the Prairie Ablaze", "Sparks of
Moth Fire", "Fallen Starlight", "A Corner of Divinity", "Residence of Stars" (Space Rift plays it too, owner 2026-11-09),
and a Nether King cell's own film, "Nether King <Divinity> <n>" (n: 0 its Source, 1 and 2 its Offspring; 1 cell each).
"""

import json
import struct
import sys
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "data" / "icons" / "slates_hd"
PITCHES = np.arange(176.0, 196.0, 1.0)   # the recordings' cell size is found among these (188 at the owner's setup)
EMBLEM_W, EMBLEM_TOP, EMBLEM_ASPECT = 0.695, 0.21, 1.373
OUTER = 22         # recording pixels inside a slate's outer edge that are its outline and the gap
INNER = 7          # each side of a line between two of its cells
BRIGHTEN = 0.28    # the emblem brightens what is under it x1.28: undone where it is used
UNDER_EMBLEM = 0.0    # how much a pixel under an emblem counts (undone): none, its ghost showed (owner 2026-11-09)
SIDE = 96          # each cell's size in the saved frames
FPS = 15           # owner, 2026-11-09: fewer looked slow and swimming
LONGEST = 40.0     # seconds of loop at most
CROSS = 1.0        # seconds
QUALITY = 85

# The emblem, in its own box (0..1 both ways): as emblemPath() in app/SlateEditor.cpp.
DIAMOND = [(0.5, 0.0), (0.6, 0.18), (0.5, 0.325), (0.4, 0.18)]
BODY = [(0.0, 0.192), (0.069, 0.281), (0.241, 0.282), (0.436, 0.580), (0.5, 1.0), (0.564, 0.580), (0.759, 0.282),
        (0.931, 0.281), (1.0, 0.192), (0.709, 0.192), (0.5, 0.52), (0.291, 0.192)]
HOOK = [(0.734, 0.441), (0.620, 0.605), (0.742, 0.790), (0.816, 0.688), (0.736, 0.578), (0.736, 0.555), (0.757, 0.528),
        (0.769, 0.528), (0.897, 0.697), (0.899, 0.662)]
POLYS = (DIAMOND, BODY, HOOK, [(1 - x, y) for x, y in HOOK])


def emblem_polys(left: float, top: float, pitch: float):
    """The emblem's polygons in a cell whose top-left corner is (left, top)."""
    w = EMBLEM_W * pitch
    h = w / EMBLEM_ASPECT
    ox, oy = left + (pitch - w) / 2, top + EMBLEM_TOP * pitch
    return [np.array([[ox + x * w, oy + y * h] for x, y in poly]) for poly in POLYS]


def emblem_template(pitch: float):
    """The emblem, white on black, as the recordings show it, and where its cell's top-left corner is from the
    template's."""
    w = EMBLEM_W * pitch
    pad = 12
    left, top = pad - (pitch - w) / 2, pad - EMBLEM_TOP * pitch
    img = np.zeros((int(w / EMBLEM_ASPECT + 2 * pad), int(w + 2 * pad)), np.float32)
    for poly in emblem_polys(left, top, pitch):
        cv2.fillPoly(img, [(poly * 16).astype(np.int32)], 1.0, lineType=cv2.LINE_AA, shift=4)
    return cv2.GaussianBlur(img, (0, 0), 1.0), left, top


def frames_of(path: str):
    clip = cv2.VideoCapture(path)
    while True:
        ok, frame = clip.read()
        if not ok:
            return
        yield frame


def survey(path: str):
    """The recording's average frame, how much each pixel changes, its frame rate and frame count."""
    clip = cv2.VideoCapture(path)
    fps = clip.get(cv2.CAP_PROP_FPS) or 30.0
    s = s2 = total = None
    n = count = 0
    for k, frame in enumerate(frames_of(path)):
        count = k + 1
        if k % 3:
            continue
        f = frame.astype(np.float32)
        g = f.mean(2)
        s = f if s is None else s + f
        total = g if total is None else total + g
        s2 = g * g if s2 is None else s2 + g * g
        n += 1
    if n < fps * (CROSS + 2) / 3:
        sys.exit(f"{path}: too short")
    grey = total / n
    return s / n, np.sqrt(np.maximum(s2 / n - grey * grey, 0)), fps, count


def find_grid(mean: np.ndarray, spread: np.ndarray):
    """The cell size, the top-left corner of the grid's cell (0, 0) and the slates' cells (column, row)."""
    grey = mean.mean(2)
    detail = (grey - cv2.GaussianBlur(grey, (0, 0), 12)).astype(np.float32)
    best = None
    for pitch in PITCHES:
        tpl, dx, dy = emblem_template(pitch)
        if detail.shape[0] < tpl.shape[0] or detail.shape[1] < tpl.shape[1]:
            continue
        score = cv2.matchTemplate(detail, tpl, cv2.TM_CCOEFF_NORMED)
        if best is None or score.max() > best[0]:
            best = (score.max(), pitch, score, dx, dy)
    if best is None:
        sys.exit("recording smaller than one emblem")
    _, pitch, score, dx, dy = best
    found = []
    while True:
        _, top, _, (x, y) = cv2.minMaxLoc(score)
        if top < 0.5 and (found or top < 0.2):   # a faint emblem (gold on gold) is still the one emblem
            break
        found.append((x + dx, y + dy))
        cv2.rectangle(score, (int(x - pitch / 2), int(y - pitch / 2)), (int(x + pitch / 2), int(y + pitch / 2)), -1, -1)
    if not found:
        sys.exit("no emblem found")
    fx0, fy0 = found[0]
    x0 = float(np.mean([x - round((x - fx0) / pitch) * pitch for x, _ in found]))
    y0 = float(np.mean([y - round((y - fy0) / pitch) * pitch for _, y in found]))
    # Every grid cell (in sight, at least half of it) that moves like a slate: the emblems' and any the matching missed.
    H, W = grey.shape

    def middle(x, y):
        return spread[max(0, int(y + pitch * 0.3)):int(y + pitch * 0.7), max(0, int(x + pitch * 0.3)):int(x + pitch * 0.7)]

    moving = float(np.median([middle(x, y).mean() for x, y in found]))
    cells = set()
    for r in range(-8, 9):
        for c in range(-8, 9):
            x, y = x0 + c * pitch, y0 + r * pitch
            if x + pitch / 2 < 0 or y + pitch / 2 < 0 or x + pitch / 2 > W or y + pitch / 2 > H:
                continue
            emblem_here = any(abs(ex - x) < pitch / 3 and abs(ey - y) < pitch / 3 for ex, ey in found)
            m = middle(x, y)
            if emblem_here or (m.size and m.mean() > 0.4 * moving):
                cells.add((c, r))
    c0 = min(c for c, _ in cells)
    r0 = min(r for _, r in cells)
    return pitch, x0 + c0 * pitch, y0 + r0 * pitch, {(c - c0, r - r0) for c, r in cells}


def group_slates(spread: np.ndarray, pitch: float, x0: float, y0: float, cells: set):
    """The slates: cells joined where no still gap runs between them. Between two slates the board shows, which never
    changes; a slate's own cells meet at a thin line over its nebula, which does (dark nebulae are as dark as the gap,
    so it is told by its stillness, not its colour)."""
    grey = spread
    H, W = grey.shape
    dark = 0.15 * float(np.percentile(spread, 75))   # still: a fraction of how much the slates change
    parent = {c: c for c in cells}

    def root(c):
        while parent[c] != c:
            c = parent[c]
        return c

    for c, r in sorted(cells):
        for dc, dr in ((1, 0), (0, 1)):
            other = (c + dc, r + dr)
            if other not in cells:
                continue
            # The profile across the shared edge, averaged along its middle half.
            if dc:
                x = x0 + (c + 1) * pitch
                ys = slice(max(0, int(y0 + (r + 0.25) * pitch)), max(0, int(y0 + (r + 0.75) * pitch)))
                profile = grey[ys, max(0, int(x - 16)):min(W, int(x + 16))].mean(0)
            else:
                y = y0 + (r + 1) * pitch
                xs = slice(max(0, int(x0 + (c + 0.25) * pitch)), max(0, int(x0 + (c + 0.75) * pitch)))
                profile = grey[max(0, int(y - 16)):min(H, int(y + 16)), xs].mean(1)
            if profile.size and (profile < dark).sum() < 5:   # no gap: the same slate
                parent[root(other)] = root((c, r))
    slates = {}
    for c in cells:
        slates.setdefault(root(c), []).append(c)
    return list(slates.values())


def main(args: list[str]) -> None:
    if not args:
        sys.exit(__doc__)
    OUT.mkdir(parents=True, exist_ok=True)
    manifest_path = OUT / "slate_loops.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8")) if manifest_path.exists() else {}
    for arg in args:
        look, _, path = arg.partition("=")
        path, _, pick = path.partition("#")
        picked = [[tuple(int(v) for v in cell.split(",")) for cell in group.split("+")]
                  for group in pick.split(";") if group.strip()]
        plain = look.startswith("Nether King")   # no emblem
        god = look.startswith(("God of", "Goddess of"))
        # A god's picture is placed exactly (centred, its size); any other look keeps only what its recording showed
        # clean, which the app fits over the slate: its bands are wider (gold clips the emblem's glow; the Nether King's
        # outline is thick).
        outer, near = (OUTER, 5) if god else (OUTER + 8, 11)
        if not path:
            sys.exit(f"{arg}: give it as <look>=<recording.mp4>")
        mean, spread, fps, count = survey(path)
        pitch, x0, y0, cells = find_grid(mean, spread)
        slates = group_slates(spread, pitch, x0, y0, cells)
        if picked:
            missing = [c for g in picked for c in g if c not in cells]
            if missing:
                sys.exit(f"{look}: {missing} are not slate cells (they are: {sorted(cells)})")
            slates = picked
            cells = {c for s in slates for c in s}
        H, W = mean.shape[:2]

        def span(s):
            return (max(c for c, _ in s) - min(c for c, _ in s) + 1, max(r for _, r in s) - min(r for _, r in s) + 1)

        extent = max(max(span(s)) for s in slates)
        if look.startswith(("God of", "Goddess of")):
            extent = max(extent, 3)   # god slates: up to 3 cells either way
        size = extent * SIDE
        scale = SIDE / pitch

        # Each slate: where its picture lies in the recording, and how much each of its pixels counts. The emblems'
        # brightening is undone first (one map: slates never overlap in the recording).
        emblems = np.zeros((H, W), np.uint8)
        for c, r in ([] if plain else cells):
            for poly in emblem_polys(x0 + c * pitch, y0 + r * pitch, pitch):
                cv2.fillPoly(emblems, [(poly * 16).astype(np.int32)], 255, lineType=cv2.LINE_AA, shift=4)
        undo = (1 + BRIGHTEN * emblems.astype(np.float32) / 255)[..., None]
        views = []
        for s in slates:
            cs = set(s)
            w, h = span(s)
            cx = x0 + (min(c for c, _ in s) + w / 2) * pitch
            cy = y0 + (min(r for _, r in s) + h / 2) * pitch
            # recording -> picture: the slate's centre at the picture's centre, SIDE px a cell
            to_pic = np.float32([[scale, 0, size / 2 - cx * scale], [0, scale, size / 2 - cy * scale]])
            clean = np.zeros((H, W), np.uint8)
            e = int(round(pitch))
            for c, r in s:
                x, y = int(round(x0 + c * pitch)), int(round(y0 + r * pitch))

                def box(bx, by, bw, bh, value):
                    clean[max(0, by):max(0, by + bh), max(0, bx):max(0, bx + bw)] = value

                box(x, y, e, e, 255)
                for dc, dr in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                    width = INNER if (c + dc, r + dr) in cs else outer
                    if dc:
                        box(x if dc < 0 else x + e - width, y, width, e, 0)
                    else:
                        box(x, y if dr < 0 else y + e - width, e, width, 0)
                for dc, dr in ((-1, -1), (1, -1), (-1, 1), (1, 1)):   # the outline turns at a corner
                    if (c + dc, r + dr) not in cs:
                        box(x if dc < 0 else x + e - outer, y if dr < 0 else y + e - outer, outer, outer, 0)
            usable = clean.copy()   # the slate's inside, emblems too
            near_emblem = cv2.dilate(emblems, np.ones((near, near), np.uint8))
            clean[near_emblem > 0] = 0
            # Soft, so the slates blend where they meet; under an emblem a little.
            weight = np.minimum(cv2.distanceTransform(clean, cv2.DIST_L2, 5) / 8.0, 1.0).astype(np.float32)
            weight = np.maximum(weight, UNDER_EMBLEM * (cv2.erode(usable, np.ones((3, 3), np.uint8)) > 0) * (near_emblem > 0))
            views.append((to_pic, cv2.warpAffine(weight, to_pic, (size, size), flags=cv2.INTER_LINEAR)))
        total = sum(v for _, v in views)
        hole = (total < 0.02).astype(np.uint8) * 255
        unseen = float((hole > 0).mean())
        print(f"{look}: cells of {pitch:.0f} px, {len(slates)} slate(s) of {sorted(len(s) for s in slates)} cells, "
              f"picture {extent}x{extent} cells, {100 * unseen:.0f}% painted in")

        def compose(frame: np.ndarray) -> np.ndarray:
            acc = np.zeros((size, size, 3), np.float32)
            f = frame.astype(np.float32) / undo
            for to_pic, wgt in views:
                acc += cv2.warpAffine(f, to_pic, (size, size), flags=cv2.INTER_AREA) * wgt[..., None]
            pic = (acc / np.maximum(total, 1e-3)[..., None]).clip(0, 255).astype(np.uint8)
            if hole.any():   # what no slate showed clean: painted in from around it
                pic = cv2.inpaint(pic, hole, 5, cv2.INPAINT_TELEA)
            return pic

        # The frames wanted: FPS a second over the loop, and those of the CROSS seconds after it.
        length = min(LONGEST, count / fps - CROSS - 0.2)
        n = int(round(length * FPS))
        wanted = {}
        for k in range(n):
            wanted.setdefault(int(round(k / FPS * fps)), []).append(("a", k))
            if k / FPS < CROSS:
                wanted.setdefault(int(round((k / FPS + length) * fps)), []).append(("b", k))
        last = max(wanted)
        got = {"a": {}, "b": {}}
        for idx, frame in enumerate(frames_of(path)):
            if idx in wanted:
                pic = compose(frame)
                for which, k in wanted[idx]:
                    got[which][k] = pic
            if idx >= last:
                break
        # Not a god: the box the slates showed clean (their union's bounding box, each edge moved in while it was mostly
        # unseen), kept and nothing else.
        crop = (0, 0, size, size)
        if not god:
            seen = total >= 0.3
            # an emblem's hole is inside: closed up for this (painted in like any hole)
            seen = cv2.morphologyEx(seen.astype(np.uint8), cv2.MORPH_CLOSE, np.ones((SIDE // 3, SIDE // 3), np.uint8)) > 0
            ys, xs = np.nonzero(seen)
            x0c, x1c, y0c, y1c = xs.min(), xs.max() + 1, ys.min(), ys.max() + 1
            changed = True   # each edge in while its row or column is mostly unseen (inside holes are painted in)
            while changed and x1c - x0c > 8 and y1c - y0c > 8:
                changed = False
                for side in range(4):
                    edge = (seen[y0c, x0c:x1c], seen[y1c - 1, x0c:x1c], seen[y0c:y1c, x0c], seen[y0c:y1c, x1c - 1])[side]
                    if edge.mean() < 0.85:
                        changed = True
                        if side == 0: y0c += 1
                        elif side == 1: y1c -= 1
                        elif side == 2: x0c += 1
                        else: x1c -= 1
            crop = (int(x0c), int(y0c), int(x1c), int(y1c))
        blobs = []
        for k in range(n):
            pic = got["a"][k].astype(np.float32)
            if k in got["b"]:
                weight = (k / FPS) / CROSS
                pic = pic * weight + got["b"][k].astype(np.float32) * (1 - weight)
            pic = pic[crop[1]:crop[3], crop[0]:crop[2]]
            ok, jpg = cv2.imencode(".jpg", pic.clip(0, 255).astype(np.uint8), [cv2.IMWRITE_JPEG_QUALITY, QUALITY])
            blobs.append(jpg.tobytes())
        name = "loop_" + look.lower().replace("'", "").replace(" ", "_") + ".bin"
        with open(OUT / name, "wb") as f:   # "TOBLOOP1", the frame count, then each frame: its byte count and its JPEG
            f.write(b"TOBLOOP1" + struct.pack("<I", len(blobs)))
            for b in blobs:
                f.write(struct.pack("<I", len(b)) + b)
        preview = np.hstack([cv2.imdecode(np.frombuffer(blobs[k], np.uint8), cv2.IMREAD_COLOR) for k in (0, n // 3, 2 * n // 3)])
        cv2.imwrite(str(OUT / ("preview_" + name[:-4] + ".jpg")), preview)
        manifest[look] = {"file": name, "frames": n, "seconds": round(length, 3), "extent": extent,
                          "fit": "centred" if god else "cover"}   # cover: fitted over the slate, turned to lie its way
        print(f"   {n} frames over {length:.1f} s -> {name} ({sum(map(len, blobs)) / 1e6:.1f} MB)")
    manifest_path.write_text(json.dumps(manifest, indent=1), encoding="utf-8")


if __name__ == "__main__":
    main(sys.argv[1:])
