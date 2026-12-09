# lab (the engine's specification, lab/) against the running engine
# (vision/ with its C kernels, vision/native/): the same frames, the same
# terminal sizes, the cells that would go to the screen compared.
#   C path      : the C kernels sum in another order than OpenCV (float
#                 rounding, ~1e-7 relative); a cell whose measurement sits on
#                 a threshold may flip. Allowed: at most MAX_DIFF_SHARE of the
#                 cells, and the per-cell measurements within MEASURE_TOLERANCE
#   Python path : (no C library) must equal lab exactly
# Each frame and size with and without the letter fill (`f`).
# Usage: .venv/bin/python testbench/equivalence.py
import os
import subprocess
import sys
import time

import cv2
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
import lab.art as lab_art  # noqa: E402
import lab.cellgrid as lab_cg  # noqa: E402
import lab.classify as lab_cl  # noqa: E402
import lab.light as lab_light  # noqa: E402
import lab.scale as lab_sc  # noqa: E402

MAX_DIFF_SHARE = 0.001          # cells allowed to differ on the C path (0.1 %)
MEASURE_TOLERANCE = 1e-4        # relative, for cells with structure (level >= FLAT_LEVEL_MIN)
SIZES = [(270, 68), (240, 67), (120, 39), (80, 24)]
SOURCES = [("test_datas/b.mp4", (20, 45, 85, 150, 205)), ("test_datas/a.mp4", (10, 30, 60)),
           ("test_datas/k.mp4", (30, 60, 200)), ("test_datas/f.mp4", (40, 120)),
           ("test_datas/classical.jpg", None), ("test_datas/pi.jpeg", None), ("test_datas/funny2.jpeg", None)]


def frames():
    for path, times in SOURCES:
        full = os.path.join(ROOT, path)
        if not os.path.exists(full):
            continue
        if times is None:
            yield path, cv2.cvtColor(cv2.imread(full), cv2.COLOR_BGR2RGB)
            continue
        capture = cv2.VideoCapture(full)
        for seconds in times:
            capture.set(cv2.CAP_PROP_POS_MSEC, seconds * 1000.0)
            ok, bgr = capture.read()
            if ok:
                yield f"{path}@{seconds}s", cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)


def cells_of(engine, cellgrid, scale, rgb, cols, rows, fill=False):
    geometry = cellgrid.CellGeometry(cols, rows, 2.0)
    canvas = np.empty((geometry.height, geometry.width, 3), np.uint8)
    region = scale.fit_into(rgb, canvas, geometry.pixel_aspect)
    cells = np.empty((rows, cols, 4), np.uint8)
    began = time.perf_counter()
    engine.process(canvas, geometry, cells, fill=fill, region=region)
    return cells, (time.perf_counter() - began) * 1000.0, canvas, geometry, region


def report(name, ok, detail=""):
    print(f"  [{'ok' if ok else 'FAIL'}] {name}{(' - ' + detail) if detail else ''}")
    return ok


def compare(label):
    import vision.art as art
    import vision.cellgrid as cg
    import vision.classify as cl
    import vision.light as light
    import vision.native as native
    import vision.scale as sc
    exact = not native.available
    print(f"{label}: C kernels {'in use' if native.available else 'not used (' + native.reason + ')'}")
    total = differ = 0
    worst_share, worst_where = 0.0, ""
    worst_measure = 0.0
    light_diff = 0
    hysteresis_diff = 0
    previous_cells = None
    t_lab = t_run = 0.0
    for name, rgb in frames():
        for (cols, rows), fill in [(size, fill) for size in SIZES for fill in (False, True)]:
            want, ms_lab, canvas, geometry, region = cells_of(lab_art, lab_cg, lab_sc, rgb, cols, rows, fill)
            if fill:                    # the automatic light (#043) on the same canvas
                a, b = canvas.copy(), canvas.copy()
                lab_light.Light().apply(a, region)
                light.Light().apply(b, region)
                light_diff += int((a != b).any(axis=2).sum())
                # the temporal hysteresis (glyph #045 + colour) on this frame after
                # the previous one, both implementations
                if previous_cells is not None and previous_cells.shape == want.shape:
                    s1, s2 = want.copy(), want.copy()
                    lab_art.stabilise(s1, previous_cells)
                    art.stabilise(s2, previous_cells)
                    hysteresis_diff += int((s1 != s2).any(axis=2).sum())
                previous_cells = want.copy()
            got, ms_run, *_ = cells_of(art, cg, sc, rgb, cols, rows, fill)
            t_lab, t_run = t_lab + ms_lab, t_run + ms_run
            diff = int((want != got).any(axis=2).sum())
            total += rows * cols
            differ += diff
            share = diff / (rows * cols)
            if share > worst_share:
                worst_share, worst_where = share, f"{name} {cols}x{rows}{' fill' if fill else ''}"
            if not exact and not fill:
                a = lab_cl.analyse(canvas, geometry, region)
                b = cl.analyse(canvas, geometry, region)
                structure = a.level >= lab_cl.FLAT_LEVEL_MIN
                for x, y in ((a.level, b.level), (a.luma, b.luma), (a.coherence, b.coherence)):
                    scale_ = max(float(np.abs(x).max()), 1e-6)
                    worst_measure = max(worst_measure, float(np.abs(x - y)[structure].max(initial=0)) / scale_)
    results = [report("automatic light (light.Light) as lab", light_diff == 0, f"{light_diff} pixels differ"),
               report("temporal hysteresis (art.stabilise) as lab", hysteresis_diff == 0,
                      f"{hysteresis_diff} cells differ")]
    if exact:
        results.append(report("identical to lab", differ == 0, f"{differ} of {total} cells differ"))
    else:
        results.append(report("cells as lab", differ <= MAX_DIFF_SHARE * total,
                              f"{differ} of {total} differ ({100 * differ / total:.3f} %), "
                              f"worst frame {100 * worst_share:.2f} % ({worst_where})"))
        results.append(report("measurements as lab", worst_measure <= MEASURE_TOLERANCE,
                              f"largest relative difference {worst_measure:.1e}"))
    print(f"  engine time, all frames: lab {t_lab:.0f} ms, running engine {t_run:.0f} ms")
    return all(results)


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "--python-path":
        return 0 if compare("Python path (BASI_NO_NATIVE)") else 1
    ok = compare("C path")
    # the fallback in a separate process: the library is chosen at import
    env = dict(os.environ, BASI_NO_NATIVE="1")
    ok &= subprocess.run([sys.executable, __file__, "--python-path"], env=env).returncode == 0
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
