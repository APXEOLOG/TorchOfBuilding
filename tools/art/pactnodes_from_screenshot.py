"""Pactspirit wheel node pictures cut from in-game screenshots, for the nodes whose picture tlidb's CDN refuses.

Each screenshot is a rough square around one node: the round art, its silver frame with four studs, and bits of the
wheel behind it. The silver frame gives the centre and size; the art inside it is cut out as a 128x128 disc with a
transparent outside, like tlidb's pictures, and saved under the file name data/json/images.json expects in
data/icons/pactnodes/ (game art: kept out of git).

Name the screenshots after the node, as the Pactspirit page shows it, with 1 or 2 for I or II
("Elemental resistance 1.png", "Damage Affliction 2.png"), or "<Pactspirit> major.png" for a Major node
("Iron Lion major.png"). Case does not matter, and a close name ("Affliction 1", a typo) is matched and reported.

Only missing pictures are written: different Pactspirits can use different pictures for a node of the same name, so
a name is matched against the pictures we do not have yet, and a tlidb picture is never overwritten. A name that
fits more than one missing picture is reported instead of guessed.

    python tools/art/pactnodes_from_screenshot.py "Image hand offs"                       # every screenshot
    python tools/art/pactnodes_from_screenshot.py "Image hand offs" --preview sheet.png   # also a contact sheet
"""
import argparse
import difflib
import json
import math
import re
import sys
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
OUT_DIR = ROOT / "data" / "icons" / "pactnodes"
SIZE = 128          # tlidb's node pictures are 128 px
SUPERSAMPLE = 4     # the disc's edge is drawn at 4x and scaled down, for a smooth rim


def missing_targets() -> dict[str, dict[str, set[str]]]:
    """Lower-case screenshot name -> {missing picture file -> Pactspirits that use it}."""
    images = json.loads((ROOT / "data" / "json" / "images.json").read_text(encoding="utf-8"))
    pacts = json.loads((ROOT / "data" / "json" / "pactspirits.json").read_text(encoding="utf-8"))
    out: dict[str, dict[str, set[str]]] = {}
    for e in images.get("pact_nodes", []):
        if (ROOT / "data" / "icons" / e["image"]).exists():
            continue
        file = e["image"].split("/")[-1]
        if e["order"] == 10:
            key = f"{e['pactspirit']} major"
        else:
            nodes = {n.get("order"): n.get("name", "") for n in pacts.get(e["pactspirit"], {}).get("nodes", [])}
            name = nodes.get(e["order"])
            if not name:
                continue
            m = re.match(r"^(.*?)\s+(I{1,3})$", name)   # "Elemental Resistance I" -> "elemental resistance 1"
            key = f"{m.group(1)} {len(m.group(2))}" if m else name
        out.setdefault(key.lower(), {}).setdefault(file, set()).add(e["pactspirit"])
    return out


def match(key: str, names: dict[str, dict[str, set[str]]]) -> str | None:
    """The missing node name a screenshot name means: exact, a shortened form ("affliction 1"), or a close typo."""
    if key in names:
        return key
    ends = [n for n in names if n.endswith(" " + key)]
    if len(ends) == 1:
        return ends[0]
    # A typo ("Attack ans Cast Speed 2", "Servant Cool Down 1"), but never across I and II.
    number = key.rsplit(" ", 1)[-1]
    same = [n for n in names if n.rsplit(" ", 1)[-1] == number]
    close = difflib.get_close_matches(key, same, n=2, cutoff=0.85)
    return close[0] if len(close) == 1 else None


def framed_circle(px, w: int, h: int) -> tuple[float, float, float] | None:
    """Centre and art radius from the silver frame round the node, or None when there is no frame."""
    # Silver: bright and grey (low saturation). The frame ring and its studs are the main silver in the picture.
    silver = []
    for y in range(h):
        for x in range(w):
            r_, g_, b_ = px[x, y]
            hi, lo = max(r_, g_, b_), min(r_, g_, b_)
            if hi > 150 and hi - lo < 0.18 * hi:
                silver.append((x, y))
    # A frame shows as silver near the picture's edge (11% or more of the outer band in the screenshots so far); a node
    # cropped to its art has at most a few % there, even when the art itself is pale (a moon, white scales).
    m = min(w, h)
    band = [math.hypot(x - (w - 1) / 2, y - (h - 1) / 2) / m for x, y in silver]
    band_area = sum(1 for y in range(h) for x in range(w) if 0.36 <= math.hypot(x - (w - 1) / 2, y - (h - 1) / 2) / m <= 0.5)
    if sum(1 for d in band if 0.36 <= d <= 0.5) < 0.09 * band_area:
        return None
    is_silver = set(silver)
    cx, cy = (w - 1) / 2, (h - 1) / 2
    r = 0.0
    for _ in range(4):
        # Rays from the centre out to the first run of frame silver (3 pixels, so a sparkle in the art does not
        # count); a ray that leaves the picture first (a frame cut off by the screenshot) is skipped. A circle is
        # fitted through the hits (least squares), and the rays are cast again from its centre.
        hits = []
        for k in range(72):
            a = 2 * math.pi * k / 72
            run = 0
            for step in range(int(0.2 * min(w, h)), 2 * max(w, h)):
                x, y = round(cx + step * math.cos(a)), round(cy + step * math.sin(a))
                if not (0 <= x < w and 0 <= y < h):
                    break
                run = run + 1 if (x, y) in is_silver else 0
                if run == 3:
                    hits.append((cx + (step - 2) * math.cos(a), cy + (step - 2) * math.sin(a)))
                    break
        if len(hits) < 12:
            return None
        cx, cy, r = fit_circle(hits)
    return cx, cy, r * 0.94   # a little inside the frame, past the dark line between frame and art


def fit_circle(points: list[tuple[float, float]]) -> tuple[float, float, float]:
    """Least-squares circle (x^2 + y^2 + Dx + Ey + F = 0) through the points: centre and radius."""
    sx = sy = sxx = syy = sxy = sxz = syz = sz = 0.0
    n = len(points)
    for x, y in points:
        z = x * x + y * y
        sx, sy, sxx, syy, sxy = sx + x, sy + y, sxx + x * x, syy + y * y, sxy + x * y
        sxz, syz, sz = sxz + x * z, syz + y * z, sz + z
    # Normal equations for D, E, F (Cramer's rule).
    a = [[sxx, sxy, sx], [sxy, syy, sy], [sx, sy, n]]
    b = [-sxz, -syz, -sz]

    def det(m):
        return (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
                + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]))

    d = det(a)
    sol = []
    for col in range(3):
        m = [row[:] for row in a]
        for i in range(3):
            m[i][col] = b[i]
        sol.append(det(m) / d)
    dd, ee, ff = sol
    cx, cy = -dd / 2, -ee / 2
    return cx, cy, math.sqrt(max(cx * cx + cy * cy - ff, 0.0))


def cropped_circle(px, w: int, h: int) -> tuple[float, float, float]:
    """Centre and radius of a node already cropped to its art, against the wheel's dark blue-grey background."""
    def background(c) -> bool:
        r_, g_, b_ = c
        return max(c) < 80 and b_ >= r_ and b_ >= g_ - 2 and b_ - r_ <= 40
    xs, ys = [], []
    for y in range(h):
        for x in range(w):
            if not background(px[x, y]):
                xs.append(x)
                ys.append(y)
    x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
    return (x0 + x1) / 2, (y0 + y1) / 2, min(x1 - x0, y1 - y0) / 2 * 0.96


def art_disc(src: Image.Image) -> Image.Image:
    """The art of a node, as a SIZE x SIZE disc with a transparent outside."""
    rgb = src.convert("RGB")
    w, h = rgb.size
    px = rgb.load()
    cx, cy, r = framed_circle(px, w, h) or cropped_circle(px, w, h)
    # A frame cut off by the screenshot's edge: pad with transparency so the disc's box stays inside the picture.
    pad = int(math.ceil(r)) + 2
    padded = Image.new("RGBA", (w + 2 * pad, h + 2 * pad), (0, 0, 0, 0))
    padded.paste(src.convert("RGBA"), (pad, pad))
    k = SIZE * SUPERSAMPLE
    art = padded.resize((k, k), Image.LANCZOS, box=(cx + pad - r, cy + pad - r, cx + pad + r, cy + pad + r))
    mask = Image.new("L", (k, k), 0)
    ImageDraw.Draw(mask).ellipse((0, 0, k - 1, k - 1), fill=255)
    art.putalpha(Image.composite(art.getchannel("A"), mask, mask))
    return art.resize((SIZE, SIZE), Image.LANCZOS)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder", type=Path)
    ap.add_argument("--preview", type=Path, help="also save a contact sheet: each screenshot beside its cut")
    args = ap.parse_args()
    names = missing_targets()
    done, pairs = 0, []
    for shot in sorted(args.folder.glob("*.png")):
        key = re.sub(r"\s+", " ", shot.stem).strip().lower()
        name = match(key, names)
        if not name:
            print(f"  ? {shot.name}: no missing node or Major node of that name (or it is already there)")
            continue
        files = names[name]
        if len(files) > 1:
            print(f"  ? {shot.name}: '{name}' has {len(files)} different missing pictures; name it after the "
                  "Pactspirit too: " + "; ".join(f"{f} ({', '.join(sorted(p))})" for f, p in sorted(files.items())))
            continue
        file = next(iter(files))
        cut = art_disc(Image.open(shot))
        OUT_DIR.mkdir(parents=True, exist_ok=True)
        cut.save(OUT_DIR / file)
        del names[name]   # filled: a second screenshot of the same node is reported, not written twice
        pairs.append((Image.open(shot).convert("RGBA"), cut))
        print(f"  {shot.name} -> {file}" + (f" (matched '{name}')" if name != key else ""))
        done += 1
    if args.preview and pairs:
        cell = SIZE + 16
        sheet = Image.new("RGBA", (2 * cell, cell * len(pairs)), (30, 34, 46, 255))
        for i, (a, b) in enumerate(pairs):
            sheet.alpha_composite(a.resize((SIZE, SIZE), Image.LANCZOS), (8, i * cell + 8))
            sheet.alpha_composite(b, (cell + 8, i * cell + 8))
        sheet.save(args.preview)
    print(f"{done} picture(s) saved to {OUT_DIR}; {sum(len(v) for v in names.values())} still missing")
    return 0


if __name__ == "__main__":
    sys.exit(main())
