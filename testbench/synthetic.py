# Synthetic image with known structure, to check the cell classifier:
#   top-left     flat grey                      -> flat
#   top-right    horizontal gradient            -> ramp
#   bottom-left  blurred random noise           -> texture
#   bottom-right black with a filled disc (step edges) and 1-2 px lines (thin)
# Usage: .venv/bin/python testbench/synthetic.py [cols rows] [--png out.png]
import os
import sys

import cv2
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import vision.cellgrid as cg  # noqa: E402
import vision.classify as cl  # noqa: E402
import vision.scale as sc  # noqa: E402

WIDTH, HEIGHT = 1280, 960
SEED = 209


def make_image():
    image = np.zeros((HEIGHT, WIDTH, 3), dtype=np.uint8)
    half_w, half_h = WIDTH // 2, HEIGHT // 2
    image[:half_h, :half_w] = 128
    ramp = np.linspace(30, 220, half_w, dtype=np.float32)
    image[:half_h, half_w:] = ramp[None, :, None].astype(np.uint8)
    noise = np.random.default_rng(SEED).integers(0, 256, (half_h, half_w), dtype=np.uint8)
    noise = cv2.GaussianBlur(noise, (0, 0), 1.5)
    noise = cv2.normalize(noise, None, 0, 255, cv2.NORM_MINMAX)
    image[half_h:, :half_w] = noise[..., None]
    corner = image[half_h:, half_w:]
    cv2.circle(corner, (half_w // 3, half_h // 2), half_h // 4, (230, 230, 230), -1)
    for (x0, y0, x1, y1), thickness in [((340, 40, 600, 40), 2), ((560, 80, 560, 440), 2),
                                        ((330, 120, 530, 420), 1), ((330, 440, 530, 140), 1)]:
        cv2.line(corner, (x0, y0), (x1, y1), (230, 230, 230), thickness)
    return image


def regions(rows, cols):
    # cell masks of the four quadrants, one cell of margin from the seams
    masks = {}
    r2, c2 = rows // 2, cols // 2
    masks["flat (sol üst)"] = (slice(1, r2 - 1), slice(1, c2 - 1))
    masks["ramp (sağ üst)"] = (slice(1, r2 - 1), slice(c2 + 1, cols - 1))
    masks["texture (sol alt)"] = (slice(r2 + 1, rows - 1), slice(1, c2 - 1))
    masks["shapes (sağ alt)"] = (slice(r2 + 1, rows - 1), slice(c2 + 1, cols - 1))
    return masks


def main(cols=160, rows=60, png=None):
    image = make_image()
    geometry = cg.CellGeometry(cols, rows, 2.0)
    canvas = np.empty((geometry.height, geometry.width, 3), np.uint8)
    region = sc.fit_into(image, canvas, geometry.pixel_aspect)
    analysis = cl.analyse(canvas, geometry, region)
    x0, y0 = region[0] // geometry.cell_w + 1, region[1] // geometry.cell_h + 1
    x1 = (region[0] + region[2]) // geometry.cell_w - 1
    y1 = (region[1] + region[3]) // geometry.cell_h - 1
    sub = analysis.classes[y0:y1, x0:x1]
    print(f"{cols}x{rows}: edge level {analysis.edge_level:.1f}, flat level {analysis.flat_level:.1f}")
    for name, (ys, xs) in regions(*sub.shape).items():
        counts = np.bincount(sub[ys, xs].ravel(), minlength=5)
        share = counts / max(counts.sum(), 1) * 100
        print(f"  {name:20s} " + "  ".join(f"{cl.CLASS_NAMES[k]} {share[k]:5.1f}%" for k in range(5)))
    cells = np.empty((rows, cols, 4), np.uint8)
    cl.draw_classes(analysis, cells)
    if png:
        image_bgr = cv2.cvtColor(image, cv2.COLOR_RGB2BGR)
        cv2.imwrite(png, image_bgr)
    return cells


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    png = sys.argv[sys.argv.index("--png") + 1] if "--png" in sys.argv else None
    out = main(*(int(a) for a in args[:2]), png=png) if args else main(png=png)
    for line in out[..., 0]:
        print(bytes(line).decode().rstrip())
