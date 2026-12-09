# Cell classifier: what kind of structure lies behind each terminal cell.
# Built from course methods (docs/DERS_NOTLARI.txt):
#   pre-process : grey (Ders 2), median (Ders 5), min-max contrast stretch (Ders 3)
#   measure     : Sobel magnitude + direction (Ders 6); cell-scale slope from
#                 Sobel on the cell means (a coarser pyramid level)
#   thresholds  : Otsu over the cells' gradient levels (Ders 7)
#   clean-up    : isolated line cells removed, gaps closed (Ders 11)
# Classes follow the step / ramp / roof edges of Ders 6:
#   FLAT    almost no change                       -> tone (or blank)
#   RAMP    gentle change spread over the cell     -> tone ramp
#   TEXTURE strong change, directions scattered    -> tone ramp (not lines!)
#   EDGE    strong change, one direction (step)    -> line glyph
#   THIN    a thin line (roof): the gradients on its two flanks point at
#           each other and cancel when summed     -> line glyph
#
# The heavy per-pixel measurements run in C (vision/native) when the library
# is built; the Python below is the same computation, kept as the fallback.
# lab/classify.py is the specification (testbench/equivalence.py).
import cv2
import numpy as np

import vision.native as native

FLAT, RAMP, TEXTURE, EDGE, THIN = range(5)
CLASS_NAMES = ("flat", "ramp", "texture", "edge", "thin")

MEDIAN_KSIZE = 3                # Ders 5: removes salt noise, keeps edges; 5 erased 1 px lines
STRETCH_PERCENTILES = (1, 99)   # min-max stretch on robust extremes (Ders 3)
STRETCH_MIN_RANGE = 16          # flatter than this: no stretch (would amplify noise)
STATS_STEP = 4                  # percentiles from every 4th pixel
SOBEL_KSIZE = 3
# edge direction = gradient direction + 90 deg (the gradient is normal to the
# edge, Ders 6), in 4 bins with y pointing down: 0 '-', 45 '\', 90 '|', 135 '/'
DIRECTION_GLYPHS = "-\\|/"
COHERENCE_MIN = 0.55            # share of the dominant direction for a line
# roof vs step: |sum of gradient vectors| / sum of |gradients| near each pixel.
# A step edge keeps ~1; the two flanks of a thin line cancel towards 0.
CANCEL_SIGMA = 2.0              # neighbourhood of the sum (covers both flanks of a 1-3 px line)
THIN_MAX = 0.5                  # cancellation ratio below this: thin line
RAMP_SLOPE_MIN = 1.5            # grey levels per cell of cell-scale slope: a gentle ramp
EDGE_LEVEL_MIN = 40.0           # floors for the Otsu levels (Sobel units, max ~1020):
FLAT_LEVEL_MIN = 8.0            # keep flat scenes from being split into noise classes
BORDER_MARGIN = 2               # letterbox step is not structure (analysis pixels)
ANALYSIS_STEP = 2               # analyse at 1/2 resolution when the cell size allows
ANALYSIS_MIN_PIXELS = 1_000_000 # ... and the canvas is this big (small ones are cheap)


class Analysis:
    # Per-cell results; all arrays (rows, cols).
    def __init__(self, classes, direction, coherence, level, luma, colour, inside,
                 edge_level, flat_level):
        self.classes = classes          # uint8 class ids
        self.direction = direction      # uint8 0..3, dominant edge direction bin
        self.coherence = coherence      # float32 0..1
        self.level = level              # float32 mean gradient magnitude
        self.luma = luma                # float32 0..255 after contrast stretch
        self.colour = colour            # uint8 (rows, cols, 3) mean colour
        self.inside = inside            # bool, cell overlaps the image (not letterbox)
        self.edge_level = edge_level    # thresholds used for this frame
        self.flat_level = flat_level


def analysis_step(geometry):
    # the classifier needs the cell's structure, not every pixel: half
    # resolution (an 8x16 cell is read as 4x8) is 4x cheaper. Big terminals
    # upscale the source anyway, so little detail is lost.
    if geometry.width * geometry.height < ANALYSIS_MIN_PIXELS:
        return 1
    if geometry.cell_w % ANALYSIS_STEP or geometry.cell_h % ANALYSIS_STEP:
        return 1
    return ANALYSIS_STEP


def preprocess(canvas, region=None, step=1):
    grey = cv2.cvtColor(canvas, cv2.COLOR_RGB2GRAY)
    if step > 1:
        grey = cv2.resize(grey, (grey.shape[1] // step, grey.shape[0] // step),
                          interpolation=cv2.INTER_AREA)
    grey = cv2.medianBlur(grey, MEDIAN_KSIZE)
    low, high = stretch_range(grey, region)
    grey = grey.astype(np.float32)
    if high - low >= STRETCH_MIN_RANGE:
        grey = np.clip((grey - low) * np.float32(255.0 / (high - low)), 0, 255)
    return grey.astype(np.float32, copy=False)      # percentiles are float64


def stretch_range(grey, region):
    x, y, width, height = region if region else (0, 0, grey.shape[1], grey.shape[0])
    sample = grey[y:y + height:STATS_STEP, x:x + width:STATS_STEP]
    return np.percentile(sample, STRETCH_PERCENTILES)


def native_preprocess(canvas, geometry, region, step):
    # the same as preprocess() + the cells' mean colours, in C (bit for bit)
    small, colour = native.prepare(canvas, step, geometry.cell_w, geometry.cell_h)
    low, high = stretch_range(small, region)
    return native.stretch(small, low, high, high - low >= STRETCH_MIN_RANGE), colour


def clear_outside(images, region, margin):
    # zero everything outside region (shrunk by margin), in place
    x, y, width, height = region
    for image in images:
        image[:y + margin] = 0
        image[max(y + height - margin, 0):] = 0
        image[:, :x + margin] = 0
        image[:, max(x + width - margin, 0):] = 0


def otsu_level(values, floor):
    # Otsu (Ders 7) on a float array, via an 8-bit histogram of its range
    top = float(values.max()) if values.size else 0.0
    if top <= floor:
        return floor
    scaled = np.clip(values * (255.0 / top), 0, 255).astype(np.uint8).reshape(-1, 1)
    threshold, _ = cv2.threshold(scaled, 0, 255, cv2.THRESH_BINARY | cv2.THRESH_OTSU)
    return max(threshold * top / 255.0, floor)


def cell_mean(image, size):
    return cv2.resize(image, size, interpolation=cv2.INTER_AREA)


def analyse(canvas, geometry, region=None):
    rows, cols = geometry.rows, geometry.cols
    size = (cols, rows)
    step = analysis_step(geometry)
    if region:
        region = tuple(v // step for v in region)
    colour = None
    if native.available and step in (1, 2):
        grey, colour = native_preprocess(canvas, geometry, region, step)
    else:
        grey = preprocess(canvas, region, step)
    if native.available:
        votes, level, cancel, inside_mean, luma = native.cell_features(
            grey, geometry.cell_w // step, geometry.cell_h // step, region, BORDER_MARGIN, CANCEL_SIGMA)
    else:
        votes, level, cancel, inside_mean, luma = measure(grey, size, region)
    direction = votes.argmax(axis=2).astype(np.uint8)
    # coherence over the cell and its 8 neighbours: a line continues into its
    # neighbours in the same direction, texture votes at random
    pooled = cv2.boxFilter(votes, -1, (3, 3), normalize=False)
    total = pooled.sum(axis=2)
    coherence = (pooled.max(axis=2) / np.maximum(total, 1e-6)).astype(np.float32)
    cell_inside = inside_mean > 0.5
    if colour is None:
        colour = cell_mean(canvas, size)
    return decide(size, rows, cols, direction, coherence, level, cancel, cell_inside, luma, colour)


def measure(grey, size, region):
    # the per-pixel part: Sobel, direction votes, the roof test's blurs, cell
    # means (C version: vision/native/kernels.c basi_cell_features)
    gx = cv2.Sobel(grey, cv2.CV_32F, 1, 0, ksize=SOBEL_KSIZE)
    gy = cv2.Sobel(grey, cv2.CV_32F, 0, 1, ksize=SOBEL_KSIZE)
    inside = np.ones(grey.shape, dtype=np.float32)
    if region:
        clear_outside((gx, gy, inside), region, BORDER_MARGIN)
    magnitude = cv2.magnitude(gx, gy)

    # direction histogram per cell, weighted by magnitude; the edge runs at
    # gradient + 90 deg, binned to 4 directions of 45 deg (+22.5 centres them)
    edge_angle = cv2.phase(gx, gy, angleInDegrees=True)
    edge_angle += 90.0 + 22.5
    bins = (edge_angle * np.float32(1 / 45.0)).astype(np.uint8) & 3
    votes = np.stack([cell_mean(np.where(bins == k, magnitude, 0), size) for k in range(4)], axis=2)
    level = cell_mean(magnitude, size)
    # roof test: sum the gradient vectors around each pixel (Gaussian weights)
    near = (0, 0)
    resultant = cv2.magnitude(cv2.GaussianBlur(gx, near, CANCEL_SIGMA),
                              cv2.GaussianBlur(gy, near, CANCEL_SIGMA))
    spread = cv2.GaussianBlur(magnitude, near, CANCEL_SIGMA)
    cancel = cell_mean(resultant, size) / np.maximum(cell_mean(spread, size), 1e-6)
    return votes, level, cancel, cell_mean(inside, size), cell_mean(grey, size)


def decide(size, rows, cols, direction, coherence, level, cancel, cell_inside, luma, colour):
    # gentle ramps are invisible to a 3x3 Sobel (a fraction of a grey level per
    # pixel); on the grid of cell means they are a clear, steady slope
    slope = cv2.magnitude(cv2.Sobel(luma, cv2.CV_32F, 1, 0, ksize=3),
                          cv2.Sobel(luma, cv2.CV_32F, 0, 1, ksize=3)) / 8.0
    # cells next to the letterbox would see the black bar as a slope
    core = cv2.erode(cell_inside.astype(np.uint8), np.ones((3, 3), np.uint8),
                     borderType=cv2.BORDER_CONSTANT, borderValue=0)
    slope[core == 0] = 0

    edge_level = otsu_level(level[cell_inside], EDGE_LEVEL_MIN)
    smooth = level[cell_inside & (level < edge_level)]
    flat_level = otsu_level(smooth, FLAT_LEVEL_MIN) if smooth.size else FLAT_LEVEL_MIN
    flat_level = min(flat_level, edge_level)

    classes = np.full((rows, cols), FLAT, dtype=np.uint8)
    classes[(level >= flat_level) | (slope >= RAMP_SLOPE_MIN)] = RAMP
    strong = level >= edge_level
    oriented = coherence >= COHERENCE_MIN
    classes[strong & ~oriented] = TEXTURE
    classes[strong & oriented] = EDGE
    # a thin line is faint after scaling down: flat_level is enough for it
    classes[oriented & (cancel < THIN_MAX) & (level >= flat_level)] = THIN
    clean_lines(classes, level, flat_level)
    classes[~cell_inside] = FLAT

    return Analysis(classes, direction, coherence, level, luma,
                    colour, cell_inside, edge_level, flat_level)


def clean_lines(classes, level, flat_level):
    # Morphology on the binary line map (Ders 11):
    #   a line cell with no line neighbour is a speck -> texture
    #   closing (dilate, erode; 3x3) bridges one-cell gaps -> edge
    # Opening is not used: lines are one cell wide and would vanish.
    line = ((classes == EDGE) | (classes == THIN)).astype(np.uint8)
    ring = np.ones((3, 3), np.float32)
    ring[1, 1] = 0
    neighbours = cv2.filter2D(line, -1, ring, borderType=cv2.BORDER_CONSTANT)
    classes[(line == 1) & (neighbours == 0)] = TEXTURE
    line = ((classes == EDGE) | (classes == THIN)).astype(np.uint8)
    closed = cv2.morphologyEx(line, cv2.MORPH_CLOSE, np.ones((3, 3), np.uint8))
    classes[(closed == 1) & (line == 0) & (level >= flat_level)] = EDGE


# Debug view: each class in its own colour; lines show their direction.
DEBUG_GLYPHS = {FLAT: ".", RAMP: "~", TEXTURE: "%"}
DEBUG_COLOURS = np.array([(90, 90, 90), (70, 130, 255), (60, 200, 90),
                          (255, 70, 70), (255, 215, 0)], dtype=np.uint8)
DIRECTION_CODES = np.frombuffer(DIRECTION_GLYPHS.encode("ascii"), dtype=np.uint8)


def draw_classes(analysis, cells):
    classes = analysis.classes
    cells[..., 0] = ord(" ")
    for cls, glyph in DEBUG_GLYPHS.items():
        cells[classes == cls, 0] = ord(glyph)
    line = (classes == EDGE) | (classes == THIN)
    cells[line, 0] = DIRECTION_CODES[analysis.direction[line]]
    cells[..., 1:] = DEBUG_COLOURS[classes]
    cells[~analysis.inside, 0] = ord(" ")


def process(canvas, geometry, cells, region=None):
    draw_classes(analyse(canvas, geometry, region), cells)
