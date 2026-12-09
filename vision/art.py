# Art engine v1: every cell is classified first (vision/classify.py), then the
# glyph follows the class (the step / ramp / roof edges of Ders 6):
#   edge, thin          -> line glyph, chosen by template matching against
#                          the cell's Canny edge block (| / \ - _ ( ) ...)
#   ramp, texture, flat -> tone glyph from the ramp measured on the console
#                          font (ink coverage), by the cell's brightness
#   flat with `f`       -> the raw mode's letter fill (vision/fill.py): flat,
#                          not dark cells get letters / digits whose ink grows
#                          with brightness; line cells keep their line glyphs
#                          (decision 2026-12-07, #038)
# Colour: the cell's mean colour; line colours are brightened to stay visible.
# Video: a cell keeps its previous colour while its glyph is unchanged and
# the colour moved by at most COLOUR_HYSTERESIS (compression noise), so the
# core's diff sends far fewer bytes (docs/actions_taken.txt #014).
#
# Template matching (v0, kept for the line cells):
#   1. edges   : grey -> Gaussian blur (noise) -> Canny; thresholds from Otsu
#   2. per cell: the cell_w x cell_h edge block as a vector (128 for 8x16)
#   3. glyph   : the template most similar to that block (cosine similarity);
#                all line cells against all glyphs in one matrix multiply
# Templates are softened (blurred) so an edge one pixel off still matches.
import cv2
import numpy as np

import vision.cellgrid as cg
import vision.classify as cl
import vision.fill as fl
import vision.glyphs as gl

GLYPHS = "|/\\-_()<>^v',.`~:;=\"[]"
BLUR_SIGMA = 1.2                # pre-Canny noise suppression
CANNY_LOW_RATIO = 0.5           # low threshold = high * ratio
CANNY_MIN_HIGH = 40.0           # floor for the Otsu-derived high threshold
TEMPLATE_SIGMA = 1.5            # softening of the templates (tolerance to offsets)
MIN_EDGE_PIXELS = 6             # fewer Canny pixels in a line cell: use the
                                # classifier's direction glyph instead
OTSU_STEP = 4                   # Otsu threshold from every 4th pixel in each direction
BORDER_MARGIN = int(np.ceil(3 * BLUR_SIGMA)) + 1   # the blur spreads the letterbox step this far
LINE_MIN_LUMA = 110.0           # line colours are brightened up to this
COLOUR_HYSTERESIS = 8           # video: colour changes up to this (per channel) are ignored
GLYPH_HYSTERESIS = 4            # video: a glyph change with the cell's brightness moved by
                                # at most this (luma, 0-255) keeps the old glyph (#045)

# tone ramp measured on the font, light -> heavy ink (vision/glyphs.py)
TONE_CHARS, _ = gl.measured_ramp()
TONE_CODES = np.frombuffer(TONE_CHARS.encode("ascii"), dtype=np.uint8).copy()


class TemplateSet:
    # Normalised, softened templates for one cell size, built once.
    def __init__(self, chars=GLYPHS):
        self.chars = chars
        self.size = None
        self.codes = None
        self.matrix = None      # (cell_h * cell_w, glyphs), unit columns

    def get(self, cell_w, cell_h):
        if self.size != (cell_w, cell_h):
            self.codes, masks = gl.templates(self.chars, cell_w, cell_h)
            soft = np.stack([cv2.GaussianBlur(mask, (0, 0), TEMPLATE_SIGMA) for mask in masks])
            flat = soft.reshape(len(self.chars), -1)
            flat /= np.linalg.norm(flat, axis=1, keepdims=True)
            self.matrix = np.ascontiguousarray(flat.T)
            self.size = (cell_w, cell_h)
        return self.codes, self.matrix


TEMPLATES = TemplateSet()


def find_edges(canvas, region=None):
    # region: (x, y, width, height) of the image inside a letterboxed canvas;
    # the step from image to black bars is not an edge of the picture
    grey = cv2.cvtColor(canvas, cv2.COLOR_RGB2GRAY)
    grey = cv2.GaussianBlur(grey, (0, 0), BLUR_SIGMA)
    # the histogram of a 1/16 sample gives the same Otsu threshold, 16x cheaper
    sample = np.ascontiguousarray(grey[::OTSU_STEP, ::OTSU_STEP])
    otsu, _ = cv2.threshold(sample, 0, 255, cv2.THRESH_BINARY | cv2.THRESH_OTSU)
    high = max(float(otsu), CANNY_MIN_HIGH)
    edges = cv2.Canny(grey, high * CANNY_LOW_RATIO, high)
    if region is not None:
        x, y, width, height = region
        edges[:y + BORDER_MARGIN] = 0
        edges[max(y + height - BORDER_MARGIN, 0):] = 0
        edges[:, :x + BORDER_MARGIN] = 0
        edges[:, max(x + width - BORDER_MARGIN, 0):] = 0
    return edges


def brighten(colours, min_luma=LINE_MIN_LUMA):
    # scale dark line colours up (hue kept) so they read on a dark terminal
    luma = fl.luma(colours)
    gain = np.where(luma < min_luma, min_luma / np.maximum(luma, 1.0), 1.0)
    return np.clip(colours * gain[..., None], 0, 255)


def tone_codes(luma):
    # brightness 0..255 -> tone glyph: on a dark terminal more ink is brighter
    index = np.rint(luma * ((len(TONE_CODES) - 1) / 255.0)).astype(np.intp)
    return TONE_CODES[np.clip(index, 0, len(TONE_CODES) - 1)]


def line_glyphs(canvas, geometry, region, line_y, line_x, analysis, templates):
    # template matching on the Canny block; too few edge pixels: direction glyph
    codes, matrix = templates.get(geometry.cell_w, geometry.cell_h)
    edges = find_edges(canvas, region)
    pixels = geometry.cell_w * geometry.cell_h
    vectors = cg.blocks(edges, geometry)[line_y, line_x].reshape(len(line_y), pixels)
    scores = vectors.astype(np.float32) @ matrix    # (lines, glyphs); |template| = 1
    glyphs = codes[scores.argmax(axis=1)]
    sparse = np.count_nonzero(vectors, axis=1) < MIN_EDGE_PIXELS
    glyphs[sparse] = cl.DIRECTION_CODES[analysis.direction[line_y[sparse], line_x[sparse]]]
    return glyphs


def process(canvas, geometry, cells, fill=False, region=None, templates=TEMPLATES):
    # canvas: (height, width, 3) RGB at analysis resolution; cells: (rows, cols, 4) output
    # fill: the `f` choice, the letter fill of flat cells (same rule as raw)
    analysis = cl.analyse(canvas, geometry, region)
    classes = analysis.classes
    colour = analysis.colour

    cells[..., 0] = tone_codes(analysis.luma)
    cells[..., 1:] = colour
    if fill:
        mean, std = fl.cell_stats(canvas, geometry)
        fl.fill_flat(cells, mean, std)
    cells[~analysis.inside, 0] = ord(" ")

    # lines come last: they win over the tone and the fill
    line_y, line_x = np.nonzero((classes == cl.EDGE) | (classes == cl.THIN))
    if len(line_y):
        cells[line_y, line_x, 0] = line_glyphs(canvas, geometry, region, line_y, line_x,
                                               analysis, templates)
        cells[line_y, line_x, 1:] = np.rint(brighten(colour[line_y, line_x].astype(np.float32)))
    blank = cells[..., 0] == ord(" ")
    cells[blank, 1:] = 0


def stabilise(cells, previous, threshold=COLOUR_HYSTERESIS, glyph_band=GLYPH_HYSTERESIS):
    # Temporal hysteresis for video. previous: the cells sent last time (same
    # size and options).
    #   glyph : a cell whose glyph changed while its brightness moved by at
    #           most glyph_band keeps the old glyph: noise at a ramp step no
    #           longer flips it (static webcam: 4.7 -> 0.7 % of the glyphs per
    #           frame; moving video: ~3 % shown one frame late, within 4 luma)
    #   colour: where the glyph is the same and no colour channel moved by
    #           more than threshold, keep the colour on screen
    if glyph_band > 0:
        moved = np.abs(fl.luma(cells[..., 1:]) - fl.luma(previous[..., 1:]))
        hold = (cells[..., 0] != previous[..., 0]) & (moved <= glyph_band)
        cells[hold, 0] = previous[hold, 0]
    same = cells[..., 0] == previous[..., 0]
    delta = np.abs(cells[..., 1:].astype(np.int16) - previous[..., 1:]).max(axis=2)
    keep = same & (delta <= threshold)
    cells[keep, 1:] = previous[keep, 1:]
