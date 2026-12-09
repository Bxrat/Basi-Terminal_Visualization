# Flat-region fill (art mode, --fill / f key).
# A cell whose pixel block is (almost) one colour carries no structure to draw,
# so instead of a sparse ramp glyph it gets a letter / digit whose ink density
# follows the cell's brightness. Inside a density level the glyph is picked by
# a fixed hash of the cell position: the area looks textured, and in video the
# glyph only changes when the brightness level does (no flicker).
import cv2
import numpy as np

import vision.native as native

# Density levels, light ink -> heavy ink. One level per brightness band.
LEVELS = ("ijlrt1", "cvxznuso7", "aekyfhdbpq2345", "wmgAEFHKPRSUXYZ69", "MWNBQDGO08")
FLAT_STD = 12.0         # colour std (0-255) of a cell block below which it is flat
DARK_LUMA = 24.0        # flat cells darker than this stay as they are (background)
STATS_SCALE = 2         # flatness is measured on blocks shrunk by this factor
LUMA_WEIGHTS = np.array([0.299, 0.587, 0.114], dtype=np.float32)     # BT.601, RGB order


def luma(rgb):
    return rgb.astype(np.float32) @ LUMA_WEIGHTS


def cell_stats(canvas, geometry, stats_scale=STATS_SCALE):
    # Per-cell mean colour (rows, cols, 3) and colour std (rows, cols), both
    # float32. INTER_AREA to exactly cols x rows averages each block, so
    # var = E[x^2] - E[x]^2 needs two resizes and no Python loop.
    # The blocks are first shrunk by stats_scale (8x16 -> 4x8): float work
    # drops 4x, flat / not flat stays the same decision.
    if native.available and stats_scale == 2 and geometry.cell_w % 2 == 0 and geometry.cell_h % 2 == 0:
        return native.cell_stats(canvas, geometry.cell_w, geometry.cell_h)    # same result, in C
    size = (geometry.cols, geometry.rows)
    sample_w = max(1, geometry.cell_w // stats_scale)
    sample_h = max(1, geometry.cell_h // stats_scale)
    sample = cv2.resize(canvas, (geometry.cols * sample_w, geometry.rows * sample_h),
                        interpolation=cv2.INTER_AREA)
    pixels = sample.astype(np.float32)
    mean = cv2.resize(pixels, size, interpolation=cv2.INTER_AREA)
    mean_sq = cv2.resize(cv2.multiply(pixels, pixels), size, interpolation=cv2.INTER_AREA)
    variance = np.maximum(mean_sq - mean * mean, 0.0).mean(axis=2)
    return mean, np.sqrt(variance)


class Texture:
    # Glyph table for the levels and the per-position hash, rebuilt only when
    # the grid size changes.
    def __init__(self, levels=LEVELS):
        width = max(len(level) for level in levels)
        self.table = np.zeros((len(levels), width), dtype=np.uint8)
        for index, level in enumerate(levels):
            self.table[index, :len(level)] = np.frombuffer(level.encode("ascii"), dtype=np.uint8)
        self.lengths = np.array([len(level) for level in levels], dtype=np.int64)
        self.shape = None
        self.hash = None

    def position_hash(self, rows, cols):
        if self.shape != (rows, cols):
            y, x = np.mgrid[0:rows, 0:cols].astype(np.int64)
            self.hash = ((y * 73856093) ^ (x * 19349663)) & 0x7FFFFFFF
            self.shape = (rows, cols)
        return self.hash

    def glyphs(self, level):
        rows, cols = level.shape
        column = self.position_hash(rows, cols) % self.lengths[level]
        return self.table[level, column]


TEXTURE = Texture()


def fill_flat(cells, mean, std, flat_std=FLAT_STD, dark_luma=DARK_LUMA, texture=TEXTURE):
    # Overwrites the flat, non-dark cells of cells (rows, cols, 4) in place;
    # returns the mask of cells it filled.
    brightness = luma(mean)
    mask = (std < flat_std) & (brightness >= dark_luma)
    levels = len(texture.lengths)
    band = (brightness - dark_luma) * (levels / (256.0 - dark_luma))
    level = np.clip(band.astype(np.intp), 0, levels - 1)
    glyphs = texture.glyphs(level)
    cells[mask, 0] = glyphs[mask]
    cells[mask, 1:] = np.rint(mean[mask]).astype(np.uint8)
    return mask
