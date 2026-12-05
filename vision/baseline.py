# Baseline art renderer: classic luminance averaging (what aalib / jp2a do).
# Not the engine: it is the reference the engine is compared against, and the
# placeholder the bridge runs until the engine exists.
import cv2
import numpy as np

import vision.fill as fl

RAMP = " .:-=+*#%@"
RAMP_CODES = np.frombuffer(RAMP.encode("ascii"), dtype=np.uint8)


def process(canvas, geometry, cells, fill=True):
    # canvas: (height, width, 3) RGB at analysis resolution; cells: (rows, cols, 4) output.
    # fill: flat (single colour) cells get letters / digits instead (vision/fill.py).
    # INTER_AREA to exactly cols x rows = the mean colour of each cell's block.
    # With fill, the means come from cell_stats: one pass over the canvas.
    if fill:
        mean, std = fl.cell_stats(canvas, geometry)
        means = np.rint(mean).astype(np.uint8)
    else:
        means = cv2.resize(canvas, (geometry.cols, geometry.rows), interpolation=cv2.INTER_AREA)
    index = np.rint(fl.luma(means) * ((len(RAMP) - 1) / 255.0)).astype(np.intp)
    cells[..., 0] = RAMP_CODES[index]
    cells[..., 1:] = means
    if fill:
        fl.fill_flat(cells, mean, std)
