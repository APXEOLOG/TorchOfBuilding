"""The Nether King slate's animated cell, from a screen recording of one cell in game.

The game draws each Nether King's Divinity cell as a moving picture: a ghostly skull in drifting mist that brightens
and fades over about 20 s. tlidb has only a small icon with the three skulls together. This takes a recording of one
cell (the owner's, 2026-11-02: 182x184, 30 fps, one loop), cuts each frame inside the cell's magenta outline, and
saves FRAMES of them, evenly spread over the loop, side by side in rows of COLUMNS as
data/icons/slates_hd/netherking_cell_loop.jpg. The app plays them in order, crossfading, at the recording's speed.
Game art: data/icons is kept out of git.

    python tools/art/netherking_from_clip.py <recording.mp4>
"""

import sys
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "data" / "icons" / "slates_hd" / "netherking_cell_loop.jpg"
FRAMES = 42
COLUMNS = 7
SIDE = 160        # each frame's size in the sheet
INSET = 14        # pixels inside the recording's edge: past the magenta outline


def main(path: str) -> None:
    clip = cv2.VideoCapture(path)
    count = int(clip.get(cv2.CAP_PROP_FRAME_COUNT))
    if count < FRAMES:
        sys.exit(f"{path}: {count} frames, need at least {FRAMES}")
    tiles = []
    for k in range(FRAMES):
        clip.set(cv2.CAP_PROP_POS_FRAMES, k * count // FRAMES)
        ok, frame = clip.read()
        if not ok:
            sys.exit(f"{path}: frame {k * count // FRAMES} unreadable")
        h, w = frame.shape[:2]
        cell = frame[INSET:h - INSET, INSET:w - INSET]
        tiles.append(cv2.resize(cell, (SIDE, SIDE), interpolation=cv2.INTER_AREA))
    rows = [np.hstack(tiles[r:r + COLUMNS]) for r in range(0, FRAMES, COLUMNS)]
    OUT.parent.mkdir(parents=True, exist_ok=True)
    cv2.imwrite(str(OUT), np.vstack(rows), [cv2.IMWRITE_JPEG_QUALITY, 92])
    print(f"{OUT}: {FRAMES} frames of {SIDE}px, {count / clip.get(cv2.CAP_PROP_FPS):.1f} s loop")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
