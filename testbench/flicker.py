# Flicker and lag of the running worker path (vision.worker.ArtStage: light,
# engine, stabilise), measured the same way for every step of
# docs/KALITE_PLANI.txt.
#   static noisy : a clean picture with fresh Gaussian noise every frame (a
#                  still camera): every cell that changes is noise flicker
#   moving video : the share of drawn cells shown with a glyph other than the
#                  frame's own (lag of the hysteresis)
# Checks: the glyph hysteresis at least halves the noise flicker; the lag on
# moving video (cells unlike the same path without it) stays below LAG_MAX.
# Usage: .venv/bin/python testbench/flicker.py
import os
import sys

import cv2
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
import vision.art as art  # noqa: E402
import vision.bridge as br  # noqa: E402
import vision.worker as worker  # noqa: E402

COLS, ROWS = 240, 66
NOISE_STD = 6.0                 # about a webcam in normal light (measured 6.6)
FRAMES = 40
LAG_MAX = 0.05
VIDEO = ("test_datas/mc.mp4", 60.0)
STILL = "test_datas/pi.jpeg"


class Request:
    # what the core asks for by default: raw + fill, automatic light
    def __init__(self, flags=br.FLAG_FILL | br.FLAG_RAW | br.FLAG_LIGHT):
        self.width, self.height, self.aspect, self.flags = COLS, ROWS, 2.0, flags

    fill = property(lambda self: bool(self.flags & br.FLAG_FILL))
    raw = property(lambda self: bool(self.flags & br.FLAG_RAW))
    classes = property(lambda self: bool(self.flags & br.FLAG_CLASSES))
    light = property(lambda self: bool(self.flags & br.FLAG_LIGHT))


def play(frames, request, glyph_band):
    # the cells shown for each frame, through the worker's path
    stage = worker.ArtStage()
    stabilise = art.stabilise
    art.stabilise = lambda cells, previous: stabilise(cells, previous, glyph_band=glyph_band)
    try:
        shown = []
        for index, image in enumerate(frames):
            cells = np.empty((ROWS, COLS, 4), np.uint8)
            stage.fill(image, index + 1, request, cells)
            shown.append(cells.copy())
    finally:
        art.stabilise = stabilise
    return shown


def flicker(shown):
    # (glyph, colour) changes from frame to frame, shares of the drawn cells
    glyph, colour = [], []
    for previous, cells in zip(shown, shown[1:]):
        drawn = (cells[..., 0] != 32) | (previous[..., 0] != 32)
        glyph.append((cells[..., 0] != previous[..., 0])[drawn].mean())
        colour.append((cells[..., 1:] != previous[..., 1:]).any(axis=2)[drawn].mean())
    return float(np.mean(glyph)), float(np.mean(colour))


def lag(shown, reference):
    # cells whose glyph differs from the same path without the glyph hysteresis
    return float(np.mean([(a[..., 0] != b[..., 0])[(a[..., 0] != 32) | (b[..., 0] != 32)].mean()
                          for a, b in zip(shown, reference)]))


def report(name, ok, detail=""):
    print(f"  [{'ok' if ok else 'FAIL'}] {name}{(' - ' + detail) if detail else ''}")
    return ok


def main():
    rng = np.random.default_rng(3)
    clean = cv2.cvtColor(cv2.imread(os.path.join(ROOT, STILL)), cv2.COLOR_BGR2RGB).astype(np.float32)
    noisy = [np.clip(clean + rng.normal(0, NOISE_STD, clean.shape), 0, 255).astype(np.uint8)
             for _ in range(FRAMES)]
    moving = []
    capture = cv2.VideoCapture(os.path.join(ROOT, VIDEO[0]))   # test data may be missing (Pi)
    capture.set(cv2.CAP_PROP_POS_MSEC, VIDEO[1] * 1000)
    while len(moving) < FRAMES:
        got, image = capture.read()
        if not got:
            break
        moving.append(cv2.cvtColor(image, cv2.COLOR_BGR2RGB))
    print(f"flicker: {COLS}x{ROWS}, raw + fill + light, {FRAMES} frames")
    request = Request()
    band = art.GLYPH_HYSTERESIS
    off, on = flicker(play(noisy, request, 0)), flicker(play(noisy, request, band))
    print(f"  static noisy (std {NOISE_STD}): glyph flicker {100 * off[0]:.1f} % -> {100 * on[0]:.1f} %, "
          f"colour {100 * off[1]:.1f} % -> {100 * on[1]:.1f} %")
    ok = report("glyph hysteresis halves the noise flicker", on[0] <= off[0] / 2,
                f"{100 * off[0]:.1f} -> {100 * on[0]:.1f} %")
    if len(moving) < FRAMES:
        print(f"  [skip] lag on moving video - {VIDEO[0]} not found")
        return 0 if ok else 1
    moving_off, moving_on = play(moving, request, 0), play(moving, request, band)
    late = lag(moving_on, moving_off)
    print(f"  moving ({os.path.basename(VIDEO[0])}): glyph changes {100 * flicker(moving_off)[0]:.1f} % -> "
          f"{100 * flicker(moving_on)[0]:.1f} %, lag {100 * late:.1f} %")
    ok &= report("lag on moving video below 5 %", late < LAG_MAX, f"{100 * late:.1f} %")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
