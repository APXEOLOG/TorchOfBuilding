"""A sharper Pedigree of Gods slate picture, from a screen recording of the slate in game.

The owner's recording (2026-11-03: 542x542, 30 fps, 15 s) frames the slate's three-by-three bounding box with its
orange highlight frame, about 180 px a tile; the earlier cut from a board screenshot had about 133 px. The game moves
the nebula behind the portrait slowly, so this averages a few neighbouring frames (less video noise, no visible
blur), cuts inside the orange frame and clears the two cells that are not the slate's (top left, bottom right), as in
tlidb's pictures. Saved as data/icons/slates_hd/UI_MI_TalantNG_Gold_ZZ1_0_Icon_112.png, which the app prefers over
tlidb's icon. Game art: data/icons is kept out of git.

    python tools/art/pedigree_from_clip.py <recording.mp4>
"""

import sys
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "data" / "icons" / "slates_hd" / "UI_MI_TalantNG_Gold_ZZ1_0_Icon_112.png"
AT = 300            # the frame to keep: the nebula orange, as tlidb's picture has it
SPAN = 4            # frames on each side averaged with it
# Measured on the recording: the art inside the orange frame, and where the two empty cells' frame begins.
ART = (7, 6, 534, 532)              # left, top, right, bottom (px)
TOP_LEFT_EMPTY = (192, 192)         # x, y: the empty top-left cell ends here (its frame included)
BOTTOM_RIGHT_EMPTY = (350, 348)     # x, y: the empty bottom-right cell starts here


def main(path: str) -> None:
    clip = cv2.VideoCapture(path)
    count = int(clip.get(cv2.CAP_PROP_FRAME_COUNT))
    if count <= AT + SPAN:
        sys.exit(f"{path}: {count} frames, need more than {AT + SPAN}")
    clip.set(cv2.CAP_PROP_POS_FRAMES, AT - SPAN)
    frames = []
    for _ in range(2 * SPAN + 1):
        ok, frame = clip.read()
        if not ok:
            sys.exit(f"{path}: frame unreadable")
        frames.append(frame.astype(np.float32))
    still = np.clip(np.mean(frames, axis=0) + 0.5, 0, 255).astype(np.uint8)
    left, top, right, bottom = ART
    art = cv2.cvtColor(still[top:bottom, left:right], cv2.COLOR_BGR2BGRA)
    art[:TOP_LEFT_EMPTY[1] - top, :TOP_LEFT_EMPTY[0] - left, 3] = 0
    art[BOTTOM_RIGHT_EMPTY[1] - top:, BOTTOM_RIGHT_EMPTY[0] - left:, 3] = 0
    OUT.parent.mkdir(parents=True, exist_ok=True)
    cv2.imwrite(str(OUT), art)
    print(f"{OUT}: {art.shape[1]}x{art.shape[0]}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
