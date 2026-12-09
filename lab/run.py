# Run the lab engine on one image or video frame, without basi, and save what
# the terminal would show as a picture (console font, cell colours on black).
# Usage:
#   .venv/bin/python -m lab.run INPUT [--at SECONDS] [--cols 240] [--rows 67]
#                               [--raw] [--fill] [--classes] [-o OUT.png]
#   INPUT : an image, or a video (--at: the frame at that time, default 0)
#   --raw : the classic ramp + letter fill (basi's default start) instead of the engine
#   --fill: engine: letter fill of flat areas (as raw); --classes: the classifier's debug view
# Prints the engine time; the picture goes to OUT (default lab_OUT.png).
import argparse
import time

import cv2
import numpy as np

import lab.art as art
import lab.baseline as baseline
import lab.cellgrid as cg
import lab.classify as cl
import lab.glyphs as gl
import lab.scale as sc

CELL_ASPECT = 2.0               # a terminal cell is about twice as tall as wide


def read_input(path, seconds):
    image = cv2.imread(path, cv2.IMREAD_COLOR)
    if image is None:
        capture = cv2.VideoCapture(path)
        capture.set(cv2.CAP_PROP_POS_MSEC, seconds * 1000.0)
        ok, image = capture.read()
        if not ok:
            raise SystemExit(f"cannot read an image or a video frame: {path}")
    return cv2.cvtColor(image, cv2.COLOR_BGR2RGB)


def run_engine(rgb, cols, rows, mode, fill):
    geometry = cg.CellGeometry(cols, rows, CELL_ASPECT)
    canvas = np.empty((geometry.height, geometry.width, 3), np.uint8)
    region = sc.fit_into(rgb, canvas, geometry.pixel_aspect)
    cells = np.empty((rows, cols, 4), np.uint8)
    began = time.perf_counter()
    if mode == "raw":
        baseline.process(canvas, geometry, cells, fill=True)
    elif mode == "classes":
        cl.process(canvas, geometry, cells, region=region)
    else:
        art.process(canvas, geometry, cells, fill=fill, region=region)
    return cells, (time.perf_counter() - began) * 1000.0


def render(cells):
    # the cells as the console draws them: 8x16 glyphs in their colour on black
    bitmaps, mapping = gl.load_psf1(gl.CONSOLE_FONT)
    rows, cols = cells.shape[:2]
    height = bitmaps.shape[1]
    picture = np.zeros((rows * height, cols * 8, 3), np.uint8)
    for y in range(rows):
        for x in range(cols):
            code = int(cells[y, x, 0])
            if code == 32 or code not in mapping:
                continue
            block = picture[y * height:(y + 1) * height, x * 8:(x + 1) * 8]
            block[bitmaps[mapping[code]]] = cells[y, x, 1:]
    return picture


def main():
    parser = argparse.ArgumentParser(description="lab engine on one frame")
    parser.add_argument("input")
    parser.add_argument("--at", type=float, default=0.0, help="video: frame time in seconds")
    parser.add_argument("--cols", type=int, default=240)
    parser.add_argument("--rows", type=int, default=67)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--raw", action="store_true")
    group.add_argument("--classes", action="store_true")
    parser.add_argument("--fill", action="store_true")
    parser.add_argument("-o", "--out", default="lab_OUT.png")
    args = parser.parse_args()
    mode = "raw" if args.raw else "classes" if args.classes else "engine"
    cells, ms = run_engine(read_input(args.input, args.at), args.cols, args.rows, mode, args.fill)
    cv2.imwrite(args.out, cv2.cvtColor(render(cells), cv2.COLOR_RGB2BGR))
    print(f"{mode}: {args.cols}x{args.rows} in {ms:.1f} ms -> {args.out}")


if __name__ == "__main__":
    main()
