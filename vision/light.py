# Automatic brightness / contrast for dark and flat scenes (decision
# 2026-12-09, #043; Ders 3 intensity transforms, H2 automatic adaptation).
# Applied to the analysis canvas before the engine (raw and v1), so glyphs
# and colours both follow. Measured first (6 videos): darkness, not contrast,
# hides most: b.mp4 (mean 30) left 69 % of the cells blank, doom 20 %.
#   1. measure : grey of the image region (letterbox left out), every
#                SAMPLE_STEP-th pixel: mean, PERCENTILES
#   2. stretch : a mild min-max stretch, STRETCH of the way from [0, 255] to
#                [P1, P99] (a full stretch darkened the dark end: more blanks)
#   3. gamma   : brighten only, so the stretched mean comes near TARGET_MEAN:
#                g = log(TARGET_MEAN) / log(mean), at least GAMMA_MIN; a bright
#                scene keeps g = 1 (no change)
#   4. black   : a scene with P99 below BLACK_P99 is left as it is (a fade to
#                black: there is nothing to show, only noise to amplify)
#   5. video   : the three parameters follow the frames smoothly (exponential
#                average, SMOOTHING): no pumping (H2: no flicker)
#   6. apply   : the curve acts on the grey value; curve(grey) - grey is
#                added to R, G and B alike, so the differences between the
#                channels (the colour) stay as they were (#044). Scaling RGB
#                by curve(grey) / grey (#043) also scaled the faint colour
#                noise of dark compressed video: on a 16-colour console 84 %
#                (b.mp4) / 52 % (l.mp4) of the grey cells came out green or
#                purple; added: 0.4 / 1.3 %, the same blanks recovered
#
# The per-pixel part runs in C (vision/native basi_apply_light) when the
# library is built: the same numbers (testbench/equivalence.py).
import cv2
import numpy as np

import vision.native as native

TARGET_MEAN = 0.45      # brightness the gamma lifts a dark scene's mean to (0-1)
GAMMA_MIN = 0.4         # strongest brightening
STRETCH = 0.5           # share of the min-max stretch applied
PERCENTILES = (1, 99)
MIN_RANGE = 16          # flatter than this (grey levels): no stretch (noise)
BLACK_P99 = 20          # a scene darker than this stays dark
SMOOTHING = 0.25        # video: share of the new frame's parameters per frame
SAMPLE_STEP = 4


def parameters(grey):
    # grey: (h, w) uint8 sample -> (low, high, gamma) of the wanted curve
    low, high = np.percentile(grey, PERCENTILES)
    if high < BLACK_P99:
        return 0.0, 255.0, 1.0
    if high - low < MIN_RANGE:
        low, high = 0.0, 255.0
    else:
        low, high = low * STRETCH, 255.0 - (255.0 - high) * STRETCH
    mean = float(np.clip((grey.mean() - low) / (high - low), 1e-3, 1.0))
    gamma = 1.0 if mean >= TARGET_MEAN else max(np.log(TARGET_MEAN) / np.log(mean), GAMMA_MIN)
    return float(low), float(high), float(gamma)


def delta_table(low, high, gamma):
    # grey value -> what to add to its pixel's R, G, B: curve(v) - v
    levels = np.arange(256, dtype=np.float64)
    curve = 255.0 * np.clip((levels - low) / (high - low), 0.0, 1.0) ** gamma
    return (curve - levels).astype(np.float32)


class Light:
    def __init__(self):
        self.state = None       # smoothed (low, high, gamma)
        self.key = None

    def apply(self, image, region=None, key=None):
        # image: (h, w, 3) RGB uint8, changed in place inside region (x, y, w, h);
        # key: a change (other size or source) starts the smoothing anew.
        # Returns the (low, high, gamma) used.
        if key != self.key:
            self.state, self.key = None, key
        x, y, w, h = region if region else (0, 0, image.shape[1], image.shape[0])
        view = image[y:y + h, x:x + w]
        if view.size == 0:
            return self.state
        fast = native.available and image.flags["C_CONTIGUOUS"]
        if fast:                # only the sample's grey is needed (same values)
            sample = cv2.cvtColor(np.ascontiguousarray(view[::SAMPLE_STEP, ::SAMPLE_STEP]), cv2.COLOR_RGB2GRAY)
        else:
            grey = cv2.cvtColor(view, cv2.COLOR_RGB2GRAY)
            sample = grey[::SAMPLE_STEP, ::SAMPLE_STEP]
        wanted = parameters(sample)
        if self.state is None:
            self.state = wanted
        else:
            self.state = tuple(s + SMOOTHING * (n - s) for s, n in zip(self.state, wanted))
        low, high, gamma = self.state
        if gamma > 0.999 and low < 0.5 and high > 254.5:
            return self.state                           # identity: nothing to do
        table = delta_table(low, high, gamma)
        if fast:
            native.apply_light(image, (x, y, w, h), table)
            return self.state
        delta = cv2.LUT(grey, table)
        scaled = view.astype(np.float32) + delta[..., None]
        view[:] = np.clip(np.rint(scaled), 0, 255).astype(np.uint8)
        return self.state
