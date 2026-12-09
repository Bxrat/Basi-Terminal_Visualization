# Glyph templates for template matching: the bitmaps of printable ASCII
# characters, taken from the Linux console font (PSF), i.e. the exact shapes a
# TTY draws. Each template is the cell_w x cell_h ink mask of one character.
# Without a console font the shapes are rendered with OpenCV's Hershey font.
import gzip
import os

import cv2
import numpy as np

CONSOLE_FONT = "/usr/share/consolefonts/Lat15-Fixed16.psf.gz"
PSF1_MAGIC = b"\x36\x04"
PSF1_MODE512 = 0x01
PSF1_MODEHASTAB = 0x02
PSF1_SEPARATOR = 0xFFFF
PSF1_SEQUENCE = 0xFFFE
PSF1_HEADER = 4
PSF1_WIDTH = 8                  # PSF1 glyphs are always 8 pixels wide


def load_psf1(path):
    # -> (bitmaps (count, height, 8) bool, {codepoint: glyph index})
    opener = gzip.open if path.endswith(".gz") else open
    with opener(path, "rb") as stream:
        data = stream.read()
    if data[:2] != PSF1_MAGIC:
        raise ValueError(f"not a PSF1 font: {path}")
    mode, height = data[2], data[3]
    count = 512 if mode & PSF1_MODE512 else 256
    end = PSF1_HEADER + count * height
    rows = np.frombuffer(data[PSF1_HEADER:end], dtype=np.uint8).reshape(count, height)
    bitmaps = np.unpackbits(rows[..., None], axis=2).astype(bool)     # (count, height, 8), MSB left
    mapping = {}
    if mode & PSF1_MODEHASTAB:
        table = np.frombuffer(data[end:end + (len(data) - end) // 2 * 2], dtype="<u2")
        glyph, in_sequence = 0, False
        for code in table:
            if code == PSF1_SEPARATOR:
                glyph, in_sequence = glyph + 1, False
            elif code == PSF1_SEQUENCE:
                in_sequence = True
            elif not in_sequence:
                mapping.setdefault(int(code), glyph)
    else:
        mapping = {code: code for code in range(count)}
    return bitmaps, mapping


def render_hershey(char, cell_w, cell_h):
    # fallback: draw the character with OpenCV into a cell_w x cell_h mask
    scale = 4
    canvas = np.zeros((cell_h * scale, cell_w * scale), dtype=np.uint8)
    font, thickness = cv2.FONT_HERSHEY_PLAIN, scale
    font_scale = cell_h * scale / 22.0
    (width, height), _ = cv2.getTextSize(char, font, font_scale, thickness)
    origin = ((canvas.shape[1] - width) // 2, (canvas.shape[0] + height) // 2)
    cv2.putText(canvas, char, origin, font, font_scale, 255, thickness, cv2.LINE_AA)
    return cv2.resize(canvas, (cell_w, cell_h), interpolation=cv2.INTER_AREA) > 96


def templates(chars, cell_w, cell_h, font_path=CONSOLE_FONT):
    # -> (codes (count,) uint8, masks (count, cell_h, cell_w) float32 in 0..1)
    bitmaps, mapping = load_psf1(font_path) if os.path.exists(font_path) else (None, {})
    codes = np.frombuffer(chars.encode("ascii"), dtype=np.uint8).copy()
    masks = np.zeros((len(chars), cell_h, cell_w), dtype=np.float32)
    for index, char in enumerate(chars):
        glyph = mapping.get(ord(char))
        if glyph is None:
            masks[index] = render_hershey(char, cell_w, cell_h)
            continue
        bitmap = bitmaps[glyph].astype(np.float32)
        if bitmap.shape != (cell_h, cell_w):
            bitmap = cv2.resize(bitmap, (cell_w, cell_h), interpolation=cv2.INTER_AREA)
        masks[index] = bitmap
    return codes, masks


def preview(chars, cell_w=8, cell_h=16):
    # text drawing of the templates, for checking by eye
    _, masks = templates(chars, cell_w, cell_h)
    lines = []
    for row in range(cell_h):
        lines.append("  ".join("".join("#" if masks[i, row, x] > 0.5 else "." for x in range(cell_w))
                               for i in range(len(chars))))
    return "\n".join(lines)


# Tone ramp candidates: symbols only. Letters read as text, and line glyphs
# (| / \\ - _ ( ) [ ] { } < >) belong to the line class, not to shading.
RAMP_CANDIDATES = " .'`,:;=+*~^\"!?%&#$@"


def coverage(chars, cell_w=8, cell_h=16):
    # ink fraction (0..1) of each character's cell: the measured "darkness"
    _, masks = templates(chars, cell_w, cell_h)
    return masks.reshape(len(chars), -1).mean(axis=1)


def measured_ramp(candidates=RAMP_CANDIDATES, levels=None, cell_w=8, cell_h=16):
    # Characters ordered by measured ink, light -> heavy. Of characters with
    # the same ink the first candidate wins (candidate order = preference).
    # levels: pick that many, spread evenly over the ink range.
    ink = coverage(candidates, cell_w, cell_h)
    order = np.argsort(ink, kind="stable")
    chars, values = [], []
    for index in order:
        if values and abs(ink[index] - values[-1]) < 0.5 / (cell_w * cell_h):
            continue                                    # same ink as the previous step
        chars.append(candidates[index])
        values.append(float(ink[index]))
    if levels:
        targets = np.linspace(values[0], values[-1], levels)
        picks = sorted({int(np.argmin(np.abs(np.array(values) - t))) for t in targets})
        chars = [chars[i] for i in picks]
        values = [values[i] for i in picks]
    return "".join(chars), np.array(values)
