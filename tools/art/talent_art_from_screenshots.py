"""Each god's talent-page splash art, put together from the owner's in-game screenshots of the boards (2026-11-08).

The game draws the god's art behind a talent page, on the right, fading into the page's colour; a profession's page
shows its god's art (Druid's is the Goddess of Hunting's). tlidb has none of it. The owner took a screenshot of each
board, nothing hovered: a god's page and its four professions' pages show the same art, each with talents on other
cells, so what one page covers another often shows.

For each screenshot this finds the board's grid (from the talents it can see, matched to the board's cells in
talent_boards.json), then marks what the game draws over the art: every talent of that board with its point badge,
its links, the column ruler and its glow line, the header (core talent, points text, buttons), Install Prism and the
drifting sparks. The five screenshots of a god are lined up on their grids and, per pixel, the median of the ones
that show the art there is kept; what all five cover is painted in (OpenCV inpainting). The app's own talents sit on
the same grid, over most of what was painted in.

Screenshots are named by board as the game shows it ("God of Might.png", "Druid.png"), and the Base Talent Panel
selection page ("Base Talent Panel Selection.png") gives the six gods' round portraits. Saved:
data/icons/talent_art/<god slug>.jpg (God_of_Might.jpg, the page right of column 2) and <god slug>.json, where the
grid lands in it (x0, y0: column 0 / row 0's centre; dx, dy: the step between columns / rows; r: a talent's radius),
so the app can line the art up with its own board; portrait_<god slug>.png; and _contact_sheet.jpg to look them over.
Game art: data/icons is kept out of git.

    python tools/art/talent_art_from_screenshots.py "<folder of screenshots>"
"""

import json
import sys
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "data" / "icons" / "talent_art"
GODS = {   # as TalentEditor's professions()
    "God_of_Might": ["The_Brave", "Onslaughter", "Warlord", "Warrior"],
    "Goddess_of_Hunting": ["Marksman", "Bladerunner", "Druid", "Assassin"],
    "Goddess_of_Knowledge": ["Magister", "Arcanist", "Elementalist", "Prophet"],
    "God_of_War": ["Shadowdancer", "Ronin", "Ranger", "Sentinel"],
    "Goddess_of_Deception": ["Shadowmaster", "Psychic", "Warlock", "Lich"],
    "God_of_Machines": ["Machinist", "Steel_Vanguard", "Alchemist", "Artisan"],
}
FROM_COLUMN = 2     # the saved art starts at this column (left of it the page is plain background)


class Grid:
    def __init__(self, x0: float, dx: float, y0: float, dy: float, r: float):
        self.x0, self.dx, self.y0, self.dy, self.r = x0, dx, y0, dy, r

    def at(self, c: float, row: float) -> tuple[int, int]:
        return int(round(self.x0 + c * self.dx)), int(round(self.y0 + row * self.dy))


def circles(img: np.ndarray) -> np.ndarray:
    h = img.shape[0]
    gray = cv2.medianBlur(cv2.cvtColor(img, cv2.COLOR_BGR2GRAY), 5)
    found = cv2.HoughCircles(gray, cv2.HOUGH_GRADIENT, 1.2, int(0.08 * h), param1=110, param2=32,
                             minRadius=int(0.030 * h), maxRadius=int(0.046 * h))
    if found is None:
        return np.zeros((0, 3))
    c = found[0]
    return c[c[:, 1] > 0.30 * h]


def on_grid(values: np.ndarray, low: float, high: float) -> tuple[float, float, np.ndarray]:
    """The step (between low and high) and phase most of the values sit on, and which values do (other circles,
    such as the page list's emblems, are off it)."""
    best = (0, 0.0, 0.0)
    for step in np.linspace(low, high, 120):
        for phase in np.linspace(0, step, 60, endpoint=False):
            off = np.abs((values - phase + step / 2) % step - step / 2)
            hits = int((off < 0.08 * step).sum())
            if hits > best[0]:
                best = (hits, step, phase)
    _, step, phase = best
    inside = np.abs((values - phase + step / 2) % step - step / 2) < 0.08 * step
    return step, phase, inside


def fit_axis(values: np.ndarray, step: float) -> tuple[np.ndarray, float, float]:
    """Indexes (from the smallest value) and a least-squares start and step for evenly spaced values."""
    index = np.round((values - values.min()) / step)
    if len(set(index)) > 1:
        step, start = np.polyfit(index, values, 1)
    else:
        start = values.min()
    return np.round((values - start) / step).astype(int), float(start), float(step)


def grid_of(img: np.ndarray, board: dict) -> Grid:
    found = circles(img)
    r = float(np.median(found[:, 2]))
    step_x, _, in_x = on_grid(found[:, 0], 5.0 * r, 6.4 * r)
    step_y, _, in_y = on_grid(found[:, 1], 2.2 * r, 2.9 * r)
    found = found[in_x & in_y]
    ci, xs, dx = fit_axis(found[:, 0], step_x)
    ri, ys, dy = fit_axis(found[:, 1], step_y)
    cells = {(n["col"], n["row"]) for n in board["nodes"]}
    seen = list(zip(ci, ri))
    # Which board column and row the leftmost and topmost found talents are: the shift that puts most of them on
    # the board's talents.
    best = max(((kc, kr) for kc in range(7) for kr in range(5)),
               key=lambda k: sum((c + k[0], rr + k[1]) in cells for c, rr in seen))
    return Grid(xs - best[0] * dx, dx, ys - best[1] * dy, dy, r)


def mask_of(img: np.ndarray, board: dict, g: Grid) -> np.ndarray:
    h, w = img.shape[:2]
    hsv = cv2.cvtColor(img, cv2.COLOR_BGR2HSV)
    sat, val = hsv[..., 1], hsv[..., 2]
    mask = np.zeros((h, w), np.uint8)
    r = g.r
    for n in board["nodes"]:
        x, y = g.at(n["col"], n["row"])
        cv2.circle(mask, (x, y), int(r * 1.45), 255, -1)
        cv2.circle(mask, (x + int(0.62 * r), y + int(0.62 * r)), int(0.48 * r), 255, -1)
    # And every talent seen, wherever the board's cells put it (a page's grid can be a little off).
    for x, y, rr in circles(img):
        cv2.circle(mask, (int(x), int(y)), int(rr * 1.45), 255, -1)
        cv2.circle(mask, (int(x + 0.62 * rr), int(y + 0.62 * rr)), int(0.5 * rr), 255, -1)
    band = max(5, int(0.12 * r))
    for link in board["links"]:
        a, b = g.at(*link["from"]), g.at(*link["to"])
        cv2.line(mask, a, b, 255, 2 * band)
        if a[1] != b[1]:   # a link to another row runs along its row, then bends down to the talent
            bend = (b[0] - int(1.6 * r), a[1])
            cv2.line(mask, a, bend, 255, 2 * band)
            cv2.ellipse(mask, (bend[0], b[1]), (abs(b[0] - bend[0]) + band, abs(b[1] - a[1]) + band), 0, 0, 360, 255, 3 * band)
    # The ruler one row-step above row 0, with its number boxes; the header above it on the left.
    ruler = int(g.y0 - 0.95 * g.dy)
    cv2.rectangle(mask, (0, ruler - int(0.42 * r)), (w, ruler + int(0.42 * r)), 255, -1)
    cv2.rectangle(mask, (0, 0), (g.at(3.4, 0)[0], ruler), 255, -1)
    # Install Prism: a large pale box above the ruler.
    pale = ((sat < 45) & (val > 150)).astype(np.uint8)
    pale[max(0, ruler - int(0.6 * r)):, :] = 0
    n, _, stats, _ = cv2.connectedComponentsWithStats(cv2.morphologyEx(pale, cv2.MORPH_CLOSE, np.ones((15, 15), np.uint8)))
    for i in range(1, n):
        x, y, bw, bh, area = stats[i]
        if area > 0.002 * w * h and bw > 2.5 * bh:
            cv2.rectangle(mask, (x - 14, y - 14), (x + bw + 14, y + bh + 14), 255, -1)
    # The glow line down the furthest reached column.
    for c in range(7):
        x = g.at(c, 0)[0]
        strip = val[ruler:, max(0, x - band):x + band + 1]
        if strip.size and (strip > 200).mean() > 0.35:
            cv2.rectangle(mask, (x - 2 * band, ruler), (x + 2 * band, h), 255, -1)
    # Sparks: small bright, saturated flecks.
    fleck = ((sat > 100) & (val > 180)).astype(np.uint8)
    n, labels, stats, _ = cv2.connectedComponentsWithStats(fleck)
    small = [i for i in range(1, n) if stats[i][4] < 0.0004 * w * h]
    mask[np.isin(labels, small)] = 255
    return cv2.dilate(mask, np.ones((5, 5), np.uint8))


def portraits(path: Path) -> None:
    """The six gods' round portraits from the Base Talent Panel selection page, left to right as GODS lists them,
    saved as talent_art/portrait_<god slug>.png (round, see-through outside)."""
    img = cv2.imread(str(path))
    h = img.shape[0]
    gray = cv2.medianBlur(cv2.cvtColor(img, cv2.COLOR_BGR2GRAY), 5)
    found = cv2.HoughCircles(gray[: int(0.45 * h)], cv2.HOUGH_GRADIENT, 1.2, int(0.12 * h), param1=110, param2=40,
                             minRadius=int(0.055 * h), maxRadius=int(0.095 * h))
    if found is None or len(found[0]) < 6:
        print("portraits: found", 0 if found is None else len(found[0]), "of 6")
        return
    # The portraits sit in one row (other circles, the emblems below, do not); all the same size, the biggest found
    # (a portrait's inner edge can be found instead of its rim).
    found = np.round(found[0]).astype(int)
    row = int(np.median(found[:, 1]))
    circles = sorted(c.tolist() for c in found if abs(c[1] - row) < 0.03 * h)
    if len(circles) != 6:
        print("portraits: found", len(circles), "of 6 in a row")
        return
    size = int(max(c[2] for c in circles) * 0.88)
    for god, (x, y, _) in zip(GODS, circles):
        r = size
        crop = img[y - r:y + r, x - r:x + r].copy()
        alpha = np.zeros(crop.shape[:2], np.uint8)
        cv2.circle(alpha, (r, r), r - 1, 255, -1, cv2.LINE_AA)
        cv2.imwrite(str(OUT / f"portrait_{god}.png"), np.dstack([crop, alpha]))
    print("portraits: saved 6")


def main(folder: str) -> None:
    boards = {b["slug"]: b for b in json.loads((ROOT / "data" / "json" / "talent_boards.json").read_text(encoding="utf-8"))}
    by_name = {b["name"].lower(): slug for slug, b in boards.items()}
    shots = {by_name[p.stem.lower()]: p for p in Path(folder).glob("*.png") if p.stem.lower() in by_name}
    OUT.mkdir(parents=True, exist_ok=True)
    for old in OUT.glob("*.jpg"):
        old.unlink()
    if (Path(folder) / "Base Talent Panel Selection.png").exists():
        portraits(Path(folder) / "Base Talent Panel Selection.png")
    sheet = []
    for god, professions in GODS.items():
        pages = [s for s in [god] + professions if s in shots]
        if not pages:
            print("no screenshots for", god)
            continue
        loaded = []
        for slug in pages:
            img = cv2.imread(str(shots[slug]))
            g = grid_of(img, boards[slug])
            loaded.append((slug, img, g, mask_of(img, boards[slug], g)))
        # The common frame: the first page's grid, wide enough for every page.
        ref = loaded[0][2]
        scale = [ref.dx / g.dx for _, _, g, _ in loaded]
        right = max((img.shape[1] - g.x0) * s for (_, img, g, _), s in zip(loaded, scale))
        bottom = max((img.shape[0] - g.y0) * s for (_, img, g, _), s in zip(loaded, scale))
        left = ref.x0 + FROM_COLUMN * ref.dx - ref.r * 2
        top = min(-g.y0 * s for (_, _, g, _), s in zip(loaded, scale))
        W, H = int(right + ref.x0 - left), int(bottom - top)
        layers, valid = [], []
        for k, ((slug, img, g, m), s) in enumerate(zip(loaded, scale)):
            # img -> frame from the grids: x' = s * (x - g.x0) + ref.x0 - left, y' = s * (y - g.y0) - top
            a = np.float32([[s, 0, ref.x0 - left - s * g.x0], [0, s, -top - s * g.y0]])
            inside = cv2.warpAffine(np.full(img.shape[:2], 255, np.uint8), a, (W, H), flags=cv2.INTER_NEAREST) > 0
            shows = inside & (cv2.warpAffine(m, a, (W, H), flags=cv2.INTER_NEAREST) == 0)
            if k > 0:
                # The grids line pages up to a pixel or two: a small shift (found on the art both show, and kept only
                # when small) lines them up exactly. A free fit could tilt or stretch a page.
                frame = cv2.cvtColor(cv2.warpAffine(img, a, (W, H), flags=cv2.INTER_LINEAR), cv2.COLOR_BGR2GRAY)
                both = cv2.erode((shows & valid[0]).astype(np.uint8), np.ones((9, 9), np.uint8))
                shift = np.eye(2, 3, dtype=np.float32)
                try:
                    cc, shift = cv2.findTransformECC(ref_gray, frame, shift, cv2.MOTION_TRANSLATION,
                                                     (cv2.TERM_CRITERIA_EPS | cv2.TERM_CRITERIA_COUNT, 100, 1e-5), both, 3)
                    dx_, dy_ = float(shift[0, 2]), float(shift[1, 2])
                    if abs(dx_) < 6 and abs(dy_) < 6:
                        a = a.copy()
                        a[0, 2] -= dx_
                        a[1, 2] -= dy_
                    else:
                        print(f"   {slug}: shift {dx_:.1f},{dy_:.1f} too big, kept the grid's")
                except cv2.error:
                    print("  ", slug, "kept its grid alignment")
                inside = cv2.warpAffine(np.full(img.shape[:2], 255, np.uint8), a, (W, H), flags=cv2.INTER_NEAREST) > 0
                shows = inside & (cv2.warpAffine(m, a, (W, H), flags=cv2.INTER_NEAREST) == 0)
            warped = cv2.warpAffine(img, a, (W, H), flags=cv2.INTER_LINEAR)
            if k == 0:
                ref_gray = cv2.cvtColor(warped, cv2.COLOR_BGR2GRAY)
            layers.append(warped.astype(np.float32))
            valid.append(shows)
        # The god's own page first; each other page fills only what the ones before it leave, blended over a few
        # pixels at the edge so no seam shows.
        art = np.zeros((H, W, 3), np.float32)
        have = np.zeros((H, W), np.float32)   # how much of each pixel is filled
        for layer, shows in zip(layers, valid):
            soft = np.minimum(cv2.distanceTransform(shows.astype(np.uint8), cv2.DIST_L2, 5) / 10.0, 1.0)
            take = soft * (1.0 - have)
            art += take[..., None] * layer
            have += take
        art = art / np.maximum(have, 1e-6)[..., None]
        holes = have < 0.02
        art = art.clip(0, 255).astype(np.uint8)
        # The ruler covers the same band on every page: filled with the art just above and below it, mirrored, which
        # keeps it sharp (inpainting smears a band that wide).
        ruler = int(round(-0.95 * ref.dy - top))
        half = int(0.42 * ref.r) + 4
        y0, y1 = max(0, ruler - half), min(H - 1, ruler + half)
        for y in range(y0, y1 + 1):
            up, down = 2 * y0 - y - 1, 2 * y1 - y + 1
            if up < 0 or down >= H:
                continue
            t = (y - y0) / max(1, y1 - y0)   # 0 at the top edge (all from above), 1 at the bottom
            row = art[up].astype(np.float32) * (1 - t) + art[down].astype(np.float32) * t
            gap = holes[y]
            art[y][gap] = row[gap].astype(np.uint8)
            holes[y][gap] = False
        # What no page shows: filled at a quarter of the size and blown up, smooth rather than smeared. The shrink
        # averages only shown pixels (the holes' black would darken the fill and leave dark rims), and the fill reaches
        # a few pixels past each hole to cover the rim of a talent disc the mask just missed.
        empty = holes.copy()   # pixels no page shows: all fill, whatever the blend below
        holes = cv2.dilate(holes.astype(np.uint8), cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (7, 7))) > 0
        shown = (~holes).astype(np.float32)
        size = (W // 4, H // 4)
        weight = cv2.resize(shown, size, interpolation=cv2.INTER_AREA)
        small = cv2.resize(art.astype(np.float32) * shown[..., None], size, interpolation=cv2.INTER_AREA)
        small = (small / np.maximum(weight, 1e-6)[..., None]).clip(0, 255).astype(np.uint8)
        small_holes = (weight < 0.25).astype(np.uint8) * 255
        smooth = cv2.resize(cv2.inpaint(small, small_holes, 9, cv2.INPAINT_TELEA), (W, H), interpolation=cv2.INTER_CUBIC)
        smooth = cv2.GaussianBlur(smooth, (0, 0), 4).astype(np.float32)
        edge = np.minimum(cv2.distanceTransform(holes.astype(np.uint8), cv2.DIST_L2, 5) / 5.0, 1.0)[..., None]
        edge[empty] = 1.0
        art = (art.astype(np.float32) * (1 - edge) + smooth * edge).clip(0, 255).astype(np.uint8)
        cv2.imwrite(str(OUT / f"{god}.jpg"), art, [cv2.IMWRITE_JPEG_QUALITY, 90])
        (OUT / f"{god}.json").write_text(json.dumps({
            "x0": round(ref.x0 - left, 1), "y0": round(-top, 1), "dx": round(ref.dx, 1), "dy": round(ref.dy, 1),
            "r": round(ref.r, 1), "pages": pages}, indent=1))
        print(f"{god}: {len(pages)} pages, {holes.mean() * 100:.1f}% painted in, {W}x{H}")
        thumb = cv2.resize(art, (700, int(H * 700 / W)))[:520]
        cv2.putText(thumb, god, (10, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.9, (255, 255, 255), 2)
        sheet.append(cv2.copyMakeBorder(thumb, 0, 520 - thumb.shape[0], 0, 0, cv2.BORDER_CONSTANT))
    rows = [np.hstack(sheet[i:i + 3] + [np.zeros_like(sheet[0])] * (3 - len(sheet[i:i + 3]))) for i in range(0, len(sheet), 3)]
    cv2.imwrite(str(OUT / "_contact_sheet.jpg"), np.vstack(rows), [cv2.IMWRITE_JPEG_QUALITY, 85])


if __name__ == "__main__":
    main(sys.argv[1])
