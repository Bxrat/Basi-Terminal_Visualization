# End-to-end scenarios: basi in a pty, checked from what the terminal shows.
# Usage: .venv/bin/python testbench/scenarios.py [release|debug]
import os
import signal
import sys
import tempfile

import cv2
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import lab.light as lab_light  # noqa: E402
import testbench.ptyterm as pt  # noqa: E402
import vision.art as art  # noqa: E402
import vision.baseline as baseline  # noqa: E402
import vision.cellgrid as cg  # noqa: E402
import vision.classify as cl  # noqa: E402
import vision.scale as sc  # noqa: E402
import vision.sources as src  # noqa: E402

IMAGE = "test_datas/classical.jpg"
CELL_ASPECT = 2.0       # the core's encoder_pixel_aspect(ENC_ASCII)


def expected_cells(path, rows, cols, fill=False, raw=False, classes=False, light=True):
    # what the worker computes, done independently here; light: the automatic
    # brightness (on by default in basi, `b` / --no-light), from lab/light.py
    image = src.open_source(os.path.join(pt.ROOT, path)).read(0.0)
    geometry = cg.CellGeometry(cols, rows, CELL_ASPECT)
    canvas = np.empty((geometry.height, geometry.width, 3), np.uint8)
    region = sc.fit_into(image, canvas, geometry.pixel_aspect)
    if light:
        lab_light.Light().apply(canvas, region)
    cells = np.empty((rows, cols, 4), np.uint8)
    if classes:
        cl.process(canvas, geometry, cells, region=region)
    elif raw:
        baseline.process(canvas, geometry, cells, fill=fill)
    else:
        art.process(canvas, geometry, cells, fill=fill, region=region)
    return cells


def compare(session, path, rows, cols, fill=False, raw=False, classes=False, light=True):
    view_rows = rows - 1                        # last row is the status bar
    want = expected_cells(path, view_rows, cols, fill, raw, classes, light)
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
    letters = lambda: sum(ch.isalnum() for line in s.screen.text(29) for ch in line)
    letters_before = letters()
    s.send(b"f", 0.8)                                       # letter fill of flat areas, while paused
    glyph_errors, color_errors, total = compare(s, IMAGE, 30, 100, fill=True)
    letters_after = letters()
    results.append(report("f (letter fill, as raw) while paused 100x30", glyph_errors == 0
                          and color_errors == 0 and letters_after > letters_before,
                          f"glyph diff {glyph_errors}, colour diff {color_errors}, "
                          f"letter / digit cells {letters_before} -> {letters_after}"))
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
    results.append(report("f -> art+fill", "art+fill" in status_line()))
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


VGA16 = [(0, 0, 0), (170, 0, 0), (0, 170, 0), (170, 85, 0), (0, 0, 170), (170, 0, 170), (0, 170, 170),
         (170, 170, 170), (85, 85, 85), (255, 85, 85), (85, 255, 85), (255, 255, 85), (85, 85, 255),
         (255, 85, 255), (85, 255, 255), (255, 255, 255)]


def console_palette():
    # the Linux console's 16 colours, as the core reads them (VGA when unreadable)
    try:
        channels = [open(f"/sys/module/vt/parameters/default_{c}").read().strip().split(",")
                    for c in ("red", "grn", "blu")]
        return [tuple(int(channels[c][i]) for c in range(3)) for i in range(16)]
    except (OSError, ValueError, IndexError):
        return VGA16


def linear(rgb):
    c = np.asarray(rgb, float) / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((np.maximum(c, 0) + 0.055) / 1.055) ** 2.4)


def lab(rgb):
    # sRGB -> CIE LAB (D65), the core's formula (palette.c)
    return lab_of_linear(linear(rgb))


def lab_of_linear(c):
    xyz = c @ np.array([[0.4124, 0.2126, 0.0193], [0.3576, 0.7152, 0.1192], [0.1805, 0.0722, 0.9505]])
    xyz = xyz / np.array([0.95047, 1.0, 1.08883])
    f = np.where(xyz > 216 / 24389, np.cbrt(xyz), (24389 / 27 * xyz + 16) / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)


def expected_nearest(rgb, palette):
    # the plain nearest console colour in LAB (never black): the reference the
    # hue rule is compared with
    q = np.clip((np.asarray(rgb, int) * 63 + 127) // 255, 0, 63)      # the core's 64 rounded levels
    q = (q * 255 + 31) // 63
    d = ((lab(q)[..., None, :] - lab(np.array(palette[1:]))) ** 2).sum(-1)
    return d.argmin(-1) + 1


GREYS_VISIBLE = np.array([8, 7, 15])
CHROMATIC = np.array([1, 2, 3, 4, 5, 6, 9, 10, 11, 12, 13, 14])


def expected_console_index(rgb, palette):
    # the core's 16-colour rule for glyphs on the default background (palette.c
    # hue_rule, through its 6-bit rounded table): LAB chroma < 10 -> the grey of the
    # nearest lightness (never black); else the colour of the nearest hue,
    # weighed with lightness (30 degrees ~ 25 lightness)
    q = np.clip((np.asarray(rgb, int) * 63 + 127) // 255, 0, 63)      # the core's 64 rounded levels
    q = (q * 255 + 31) // 63
    t = lab(q)
    p = lab(np.array(palette, float))
    hue_p = np.arctan2(p[:, 2], p[:, 1]) * (180.0 / np.pi)
    chroma = np.sqrt(t[..., 1] ** 2 + t[..., 2] ** 2)
    grey = GREYS_VISIBLE[np.abs(t[..., 0][..., None] - p[GREYS_VISIBLE, 0]).argmin(-1)]
    hue = np.arctan2(t[..., 2], t[..., 1]) * (180.0 / np.pi)
    turn = np.fmod(np.abs(hue[..., None] - hue_p[CHROMATIC]), 360.0)
    turn = np.where(turn > 180.0, 360.0 - turn, turn)
    d = (turn / 30.0) ** 2 + ((t[..., 0][..., None] - p[CHROMATIC, 0]) / 25.0) ** 2
    return np.where(chroma < 10.0, grey, CHROMATIC[d.argmin(-1)])


def console_colours(binary):
    # TERM=linux: 16 colours from the console palette by the hue rule (greys
    # stay grey, any hue gets its palette colour), no invisible (black)
    # glyphs; checked cell by cell against an independent computation (#034, #041)
    print("16 colours on the Linux console (TERM=linux)")
    palette = console_palette()
    to_index = {rgb: i for i, rgb in enumerate(pt.ANSI16)}         # the emulator shows xterm RGB
    folder = tempfile.mkdtemp(prefix="basi_colours_")
    view = 39
    results, last = [], None
    # every hue across, bright to dark downwards; then the same muted (as in games and films)
    for name, saturation in (("sweep", 255), ("muted", 70)):
        hsv = np.zeros((360, 640, 3), np.uint8)
        hsv[..., 0] = np.linspace(0, 179, 640)[None, :]
        hsv[..., 1] = saturation
        hsv[..., 2] = np.linspace(255, 40, 360)[:, None]
        path = os.path.join(folder, f"{name}.png")
        cv2.imwrite(path, cv2.cvtColor(hsv, cv2.COLOR_HSV2BGR))
        want = expected_cells(path, view, 120, fill=True, raw=True)
        drawn = want[..., 0] != ord(" ")
        s = pt.Session([path], rows=40, cols=120, binary=binary, env={"TERM": "linux", "COLORTERM": ""})
        s.pump(1.5)
        got = np.array([[to_index.get(tuple(int(v) for v in s.screen.fg[y, x]), -1) for x in range(120)]
                        for y in range(view)])
        expect = expected_console_index(want[..., 1:], palette)
        wrong = int((got[drawn] != expect[drawn]).sum())
        used = sorted(set(got[drawn].tolist()))
        if name == "sweep":
            results.append(report("16-colour mode chosen", " 16 " in "".join(s.screen.glyph[-1])))
            results.append(report(f"{name}: colours used", len(used) >= 12, f"{len(used)} of 16: {used}"))
        results += [report(f"{name}: every glyph as the hue rule says", wrong == 0,
                           f"{int(drawn.sum())} glyphs, {wrong} differ"),
                    report(f"{name}: no black glyphs on the default background", not (got[drawn] == 0).any())]
        if name == "muted":
            greys = (7, 8, 15)
            plain = float(np.isin(expected_nearest(want[..., 1:], palette)[drawn], greys).mean())
            shown = float(np.isin(got[drawn], greys).mean())
            results.append(report("muted colours keep their hue (fewer greys)", shown < plain - 0.2,
                                  f"grey share {100 * plain:.0f} % nearest colour -> {100 * shown:.0f} % on screen"))
        status = s.finish()
        results.append(report(f"{name}: exit", status == 0 and s.restored(), f"code {status}"))
        last = s
    return all(results), last


def light_correction(binary):
    # a dark picture: with the automatic light (default) far fewer cells stay
    # blank, the screen exactly lab/light.py + the engine; b turns it off
    print("automatic light (dark scenes)")
    # every hue, dark (value 70 -> 15): a dim scene without true black areas
    dark = os.path.join(tempfile.mkdtemp(prefix="basi_dark_"), "dark.png")
    hsv = np.zeros((360, 640, 3), np.uint8)
    hsv[..., 0] = np.linspace(0, 179, 640)[None, :]
    hsv[..., 1] = 160
    hsv[..., 2] = np.linspace(70, 15, 360)[:, None]
    cv2.imwrite(dark, cv2.cvtColor(hsv, cv2.COLOR_HSV2BGR))
    blank = lambda cells: float(((cells[..., 0] == ord(" ")) | (cells[..., 0] == ord("."))).mean())
    s = pt.Session([dark], rows=40, cols=120, binary=binary)
    s.pump(1.5)
    glyph_errors, color_errors, total = compare(s, dark, 40, 120, fill=True, raw=True)
    with_light = blank(expected_cells(dark, 39, 120, fill=True, raw=True))
    without = blank(expected_cells(dark, 39, 120, fill=True, raw=True, light=False))
    results = [report("light on: screen == lab light + engine", glyph_errors == 0 and color_errors == 0,
                      f"glyph diff {glyph_errors}, colour diff {color_errors}"),
               report("dark picture: fewer blank cells", with_light < without - 0.2,
                      f"blank {100 * without:.0f} % -> {100 * with_light:.0f} %")]
    s.send(b"b", 0.8)
    glyph_errors, color_errors, total = compare(s, dark, 40, 120, fill=True, raw=True, light=False)
    results.append(report("b: light off, screen == engine alone, label nolight",
                          glyph_errors == 0 and color_errors == 0 and ",nolight" in "".join(s.screen.glyph[-1]),
                          f"glyph diff {glyph_errors}, colour diff {color_errors}"))
    status = s.finish()
    results.append(report("exit", status == 0 and s.restored(), f"code {status}"))
    # a dark grey screen with faint colour noise (as compressed video has), on
    # the console: brightened, it must stay grey (the light adds the same to
    # R, G, B; scaling them coloured 25 % of this picture's cells: #044)
    # video codecs store colour per block: a faint tint per 16 px block
    rng = np.random.default_rng(7)
    tint = np.repeat(np.repeat(rng.normal(0, 3.0, (23, 41, 3)), 16, 0), 16, 1)[:360, :640]
    grey = np.repeat(np.linspace(12, 60, 360)[:, None], 640, axis=1)[..., None] + tint
    noisy = os.path.join(os.path.dirname(dark), "noisy_dark.png")
    cv2.imwrite(noisy, np.clip(grey, 0, 255).astype(np.uint8))
    s = pt.Session([noisy], rows=40, cols=120, binary=binary, env={"TERM": "linux", "COLORTERM": ""})
    s.pump(1.5)
    to_index = {rgb: i for i, rgb in enumerate(pt.ANSI16)}
    want = expected_cells(noisy, 39, 120, fill=True, raw=True)
    drawn = want[..., 0] != ord(" ")
    got = np.array([[to_index.get(tuple(int(v) for v in s.screen.fg[y, x]), -1) for x in range(120)]
                    for y in range(39)])
    coloured = float((~np.isin(got[drawn], (7, 8, 15))).mean()) if drawn.any() else 0.0
    results.append(report("dark noisy grey stays grey on the console", drawn.mean() > 0.5 and coloured < 0.02,
                          f"{100 * drawn.mean():.0f} % drawn, {100 * coloured:.1f} % coloured"))
    status = s.finish()
    results.append(report("exit (console)", status == 0 and s.restored(), f"code {status}"))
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
    for scenario in (art_exact_and_resize, keys_and_modes, console_colours, light_correction, live_sources, failures):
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
