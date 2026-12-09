# The engine's C kernels (vision/native/kernels.c -> build/native/libbasi_vision.so,
# built by `make`), called through ctypes. The behaviour is specified by the
# Python laboratory (lab/); testbench/equivalence.py checks the two agree.
# Without the library (not built, other platform) `available` is False and
# the worker falls back to its OpenCV path: slower, same picture.
import ctypes
import os

import numpy as np

KERNELS_VERSION = 5             # must match BASI_KERNELS_VERSION in kernels.c
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LIBRARY = os.path.join(ROOT, "build", "native", "libbasi_vision.so")

_FLOATS = np.ctypeslib.ndpointer(dtype=np.float32, flags="C_CONTIGUOUS")
_lib = None
available = False
reason = "not loaded"


def _load():
    global _lib, available, reason
    if os.environ.get("BASI_NO_NATIVE"):
        reason = "disabled by BASI_NO_NATIVE"
        return
    try:
        lib = ctypes.CDLL(LIBRARY)
    except OSError as error:
        reason = f"cannot load {LIBRARY}: {error}"
        return
    if lib.basi_kernels_version() != KERNELS_VERSION:
        reason = f"version {lib.basi_kernels_version()} != {KERNELS_VERSION} (rebuild with make)"
        return
    lib.basi_cell_features.restype = ctypes.c_int
    lib.basi_cell_features.argtypes = [
        _FLOATS, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
        ctypes.POINTER(ctypes.c_int), ctypes.c_int, ctypes.c_float,
        _FLOATS, _FLOATS, _FLOATS, _FLOATS, _FLOATS]
    _BYTES = np.ctypeslib.ndpointer(dtype=np.uint8, flags="C_CONTIGUOUS")
    lib.basi_prepare.restype = ctypes.c_int
    lib.basi_prepare.argtypes = [_BYTES, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                 ctypes.c_int, _BYTES, _BYTES]
    lib.basi_stretch.restype = None
    lib.basi_stretch.argtypes = [_BYTES, ctypes.c_long, ctypes.c_double, ctypes.c_double, ctypes.c_int,
                                 _FLOATS]
    lib.basi_cell_stats.restype = ctypes.c_int
    lib.basi_cell_stats.argtypes = [_BYTES, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                    _FLOATS, _FLOATS]
    lib.basi_apply_light.restype = None
    lib.basi_apply_light.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_long, _FLOATS]
    lib.basi_set_threads.restype = None
    lib.basi_set_threads.argtypes = [ctypes.c_int]
    _lib, available, reason = lib, True, "loaded"


_load()


def set_threads(threads):
    # 0: up to 4, from the machine's cores (the default)
    _lib.basi_set_threads(threads)


def cell_features(grey, cell_w, cell_h, region, margin, sigma):
    # grey: (height, width) float32, a whole number of cells; region: (x, y,
    # width, height) in grey pixels or None. -> votes (rows, cols, 4), level,
    # cancel, inside, luma (rows, cols), all float32
    grey = np.ascontiguousarray(grey, dtype=np.float32)
    height, width = grey.shape
    rows, cols = height // cell_h, width // cell_w
    votes = np.empty((rows, cols, 4), np.float32)
    level, cancel, inside, luma = (np.empty((rows, cols), np.float32) for _ in range(4))
    box = (ctypes.c_int * 4)(*region) if region else None
    status = _lib.basi_cell_features(grey, width, height, cell_w, cell_h, box, margin, sigma,
                                     votes, level, cancel, inside, luma)
    if status != 0:
        raise RuntimeError(f"basi_cell_features failed ({status})")
    return votes, level, cancel, inside, luma


def prepare(canvas, step, cell_w, cell_h):
    # canvas (height, width, 3) RGB uint8 -> grey (height/step, width/step)
    # uint8 after area reduction + 3x3 median, colour (rows, cols, 3) cell means
    canvas = np.ascontiguousarray(canvas)
    height, width = canvas.shape[:2]
    grey = np.empty((height // step, width // step), np.uint8)
    colour = np.empty((height // cell_h, width // cell_w, 3), np.uint8)
    status = _lib.basi_prepare(canvas, width, height, step, cell_w, cell_h, grey, colour)
    if status != 0:
        raise RuntimeError(f"basi_prepare failed ({status})")
    return grey, colour


def stretch(grey, low, high, apply):
    out = np.empty(grey.shape, np.float32)
    _lib.basi_stretch(np.ascontiguousarray(grey), grey.size, float(low), float(high), int(apply), out)
    return out


def cell_stats(canvas, cell_w, cell_h):
    # canvas (height, width, 3) RGB uint8 -> mean (rows, cols, 3), std (rows, cols)
    # float32, as vision/fill.py cell_stats (2x2 reduced samples)
    canvas = np.ascontiguousarray(canvas)
    height, width = canvas.shape[:2]
    mean = np.empty((height // cell_h, width // cell_w, 3), np.float32)
    std = np.empty((height // cell_h, width // cell_w), np.float32)
    status = _lib.basi_cell_stats(canvas, width, height, cell_w, cell_h, mean, std)
    if status != 0:
        raise RuntimeError(f"basi_cell_stats failed ({status})")
    return mean, std


def apply_light(image, region, delta):
    # image (h, w, 3) RGB uint8 (C-contiguous), changed in place inside region
    # (x, y, w, h): RGB + delta[grey], as vision/light.py
    assert image.flags["C_CONTIGUOUS"] and image.dtype == np.uint8
    x, y, w, h = region
    start = image.ctypes.data + (y * image.shape[1] + x) * 3
    _lib.basi_apply_light(start, w, h, image.shape[1] * 3, np.ascontiguousarray(delta, np.float32))
