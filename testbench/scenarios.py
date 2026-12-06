# End-to-end scenarios: basi in a pty, checked from what the terminal shows.
# Usage: .venv/bin/python testbench/scenarios.py [release|debug]
import os
import signal
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import testbench.ptyterm as pt  # noqa: E402
import vision.art as art  # noqa: E402
import vision.baseline as baseline  # noqa: E402
import vision.cellgrid as cg  # noqa: E402
import vision.classify as cl  # noqa: E402
import vision.scale as sc  # noqa: E402
import vision.sources as src  # noqa: E402

IMAGE = "test_datas/classical.jpg"
CELL_ASPECT = 2.0       # the core's encoder_pixel_aspect(ENC_ASCII)


def expected_cells(path, rows, cols, fill=False, raw=False, classes=False):
    # what the worker computes, done independently here
    image = src.open_source(os.path.join(pt.ROOT, path)).read(0.0)
    geometry = cg.CellGeometry(cols, rows, CELL_ASPECT)
    canvas = np.empty((geometry.height, geometry.width, 3), np.uint8)
    region = sc.fit_into(image, canvas, geometry.pixel_aspect)
    cells = np.empty((rows, cols, 4), np.uint8)
    if classes:
        cl.process(canvas, geometry, cells, region=region)
    elif raw:
        baseline.process(canvas, geometry, cells, fill=fill)
    else:
        art.process(canvas, geometry, cells, fill=fill, region=region)
    return cells


def compare(session, path, rows, cols, fill=False, raw=False, classes=False):
    view_rows = rows - 1                        # last row is the status bar
    want = expected_cells(path, view_rows, cols, fill, raw, classes)
    got_glyphs = np.array([[ord(ch) for ch in line] for line in session.screen.glyph[:view_rows]])
    glyph_errors = int((got_glyphs != want[..., 0]).sum())
    drawn = want[..., 0] != ord(" ")
    color_errors = int((session.screen.fg[:view_rows][drawn] != want[..., 1:][drawn]).any(axis=1).sum())
    return glyph_errors, color_errors, view_rows * cols


def report(name, ok, detail=""):
    print(f"  [{'ok' if ok else 'FAIL'}] {name}{(' - ' + detail) if detail else ''}")
    return ok


def art_exact_and_resize(binary):
    print("art mode: screen == engine cells, through resizes")
    s = pt.Session(["--engine", IMAGE], rows=40, cols=120, binary=binary)
    s.pump(1.5)
    results = []
    for rows, cols in [(40, 120), (24, 80), (67, 240), (25, 80)]:
        if (rows, cols) != (40, 120):
            s.resize(rows, cols)
            s.pump(0.8)
        glyph_errors, color_errors, total = compare(s, IMAGE, rows, cols)
        results.append(report(f"{cols}x{rows}", glyph_errors == 0 and color_errors == 0,
                              f"{total} cells, glyph diff {glyph_errors}, colour diff {color_errors}"))
    s.send(b" ", 0.3)                                       # pause, then resize while paused
    s.resize(30, 100)
    s.pump(0.8)
    glyph_errors, color_errors, total = compare(s, IMAGE, 30, 100)
    results.append(report("resize while paused 100x30", glyph_errors == 0,
                          f"glyph diff {glyph_errors}"))
    blank_before = sum(ch == " " for line in s.screen.text(29) for ch in line)
    s.send(b"f", 0.8)                                       # empty flat areas, while paused
    glyph_errors, color_errors, total = compare(s, IMAGE, 30, 100, fill=True)
    blank_after = sum(ch == " " for line in s.screen.text(29) for ch in line)
    results.append(report("f (flat areas empty) while paused 100x30", glyph_errors == 0
                          and color_errors == 0 and blank_after > blank_before,
                          f"glyph diff {glyph_errors}, colour diff {color_errors}, "
                          f"blank cells {blank_before} -> {blank_after}"))
    s.send(b"r", 0.8)                                       # raw (baseline) while paused
    glyph_errors, color_errors, total = compare(s, IMAGE, 30, 100, fill=True, raw=True)
    results.append(report("raw while paused 100x30", glyph_errors == 0 and color_errors == 0,
                          f"glyph diff {glyph_errors}, colour diff {color_errors}"))
    s.send(b"d", 0.8)                                       # classifier debug view (wins over raw)
    glyph_errors, color_errors, total = compare(s, IMAGE, 30, 100, classes=True)
    label = "classes" in "".join(s.screen.glyph[29])
    results.append(report("classes while paused 100x30", glyph_errors == 0 and color_errors == 0
                          and label, f"glyph diff {glyph_errors}, colour diff {color_errors}, "
                          f"label {'shown' if label else 'missing'}"))
    s.send(b"d", 0.8)
    glyph_errors, color_errors, total = compare(s, IMAGE, 30, 100, fill=True, raw=True)
    results.append(report("d again: back to raw", glyph_errors == 0 and color_errors == 0,
                          f"glyph diff {glyph_errors}, colour diff {color_errors}"))
    s.send(b"rf", 0.8)                                      # back to the engine, no fill
    glyph_errors, color_errors, total = compare(s, IMAGE, 30, 100)
    results.append(report("engine again 100x30", glyph_errors == 0 and color_errors == 0,
                          f"glyph diff {glyph_errors}, colour diff {color_errors}"))
    status = s.finish()
    results.append(report("exit", status == 0 and s.restored(), f"code {status}"))
    return all(results), s


def keys_and_modes(binary):
    print("keys: mode / fill / colour / encoder / pause / help")
    # default start: raw + letter fill, the screen exactly the baseline's cells
    d = pt.Session([IMAGE], rows=40, cols=120, binary=binary)
    d.pump(1.5)
    glyph_errors, color_errors, total = compare(d, IMAGE, 40, 120, fill=True, raw=True)
    default_ok = report("default start: raw+fill, screen == baseline cells",
                        "raw+fill" in "".join(d.screen.glyph[-1]) and glyph_errors == 0 and color_errors == 0,
                        f"glyph diff {glyph_errors}, colour diff {color_errors}")
    d.finish()
    s = pt.Session(["--stats", "--engine", IMAGE], rows=40, cols=120, binary=binary)
    s.pump(1.5)
    status_line = lambda: "".join(s.screen.glyph[-1])
    results = [default_ok,
               report("--engine starts in art", " art " in status_line(), status_line().split("│")[2].strip())]
    s.send(b"f", 0.5)
    results.append(report("f -> art-flat", "art-flat" in status_line()))
    s.send(b"m", 0.6)
    results.append(report("m -> photo (half blocks drawn)", "half" in status_line()
                          and any("▀" in line for line in s.screen.text())))
    s.send(b"e", 0.6)
    results.append(report("e -> photo ascii", " ascii " in status_line()))
    s.send(b"m", 0.6)
    results.append(report("m -> back to art (no half blocks)", "art" in status_line()
                          and not any("▀" in line for line in s.screen.text())))
    for key in b"cccc":
        s.send(bytes([key]), 0.3)
    s.send(b"h", 0.3)
    s.send(b"\x1b", 0.3)
    s.send(b" ", 0.3)
    s.send(b" ", 0.3)
    status = s.finish()
    results.append(report("exit", status == 0 and s.restored(), f"code {status}"))
    return all(results), s


def failures(binary):
    print("error paths")
    results = []
    s = pt.Session(["test_datas/yok.png"], binary=binary)
    status = s.finish(quit_key=None)
    results.append(report("missing file", status == 1 and "SourceNotFound" in s.after_exit(),
                          s.after_exit().splitlines()[0] if s.after_exit() else ""))
    s = pt.Session([IMAGE], binary=binary)
    s.pump(1.0)
    s.signal(signal.SIGTERM)
    status = s.finish(quit_key=None)
    results.append(report("SIGTERM", status == 0 and s.restored(), f"code {status}"))
    cases = [(["cam:9"], None, "no such camera"),
             (["screen"], {"DISPLAY": ""}, "needs an X11 session")]
    if os.environ.get("DISPLAY"):                           # a wrong screen number needs a screen
        cases.append((["screen:9"], None, "no screen 9"))
    for args, env, expect in cases:
        s = pt.Session(args, binary=binary, env=dict(os.environ, **env) if env else None)
        status = s.finish(quit_key=None)
        first = s.after_exit().splitlines()[0] if s.after_exit() else ""
        results.append(report(" ".join(args) + (" without DISPLAY" if env else ""),
                              status == 1 and expect in first and s.restored(), first))
    return all(results), s


def live_sources(binary):
    # the desktop (X11) and the camera, when this machine has them: the
    # status bar names the source, frames are drawn, pause freezes the screen
    print("live sources: screen, camera")
    results = []
    cases = []
    if os.environ.get("DISPLAY"):
        cases.append(("screen", "scr:1"))
    if os.access("/dev/video0", os.R_OK | os.W_OK):
        cases.append(("cam", "cam:video0"))
    if not cases:
        print("  [skip] no X11 display and no camera")
        return True, None
    for spec, label in cases:
        s = pt.Session(["--raw", spec], rows=40, cols=120, binary=binary)
        s.pump(3.0)
        status_line = "".join(s.screen.glyph[-1])
        drawn = sum(ch != " " for line in s.screen.text(39) for ch in line)
        results.append(report(f"{spec}: shown", label in status_line and drawn > 100,
                              f"{drawn} cells drawn, {status_line.split('│')[1].strip()}"))
        s.send(b" ", 0.5)
        before = s.screen.text(39)
        s.pump(1.5)
        results.append(report(f"{spec}: pause freezes the picture", s.screen.text(39) == before))
        s.send(b" ", 0.3)
        status = s.finish()
        results.append(report(f"{spec}: exit", status == 0 and s.restored(), f"code {status}"))
    return all(results), s


def main(kind):
    binary = pt.DEBUG if kind == "debug" else pt.RELEASE
    print(f"binary: {binary}")
    sessions, oks = [], []
    for scenario in (art_exact_and_resize, keys_and_modes, live_sources, failures):
        ok, session = scenario(binary)
        oks.append(ok)
        if session is not None:
            sessions.append(session)
    sanitizer = [line for s in sessions for line in s.after_exit().splitlines()
                 if "Sanitizer" in line or "runtime error" in line]
    report("no sanitizer findings", not sanitizer, "; ".join(sanitizer[:3]))
    left = pt.worker_processes()
    report("no worker processes left", not left, "; ".join(left))
    print("stats (keys scenario):")
    print("  " + "\n  ".join(sessions[1].after_exit().splitlines()))
    return 0 if all(oks) and not sanitizer and not left else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else "release"))
