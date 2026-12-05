# Bridge test source: color bars, a gray ramp and a moving square.
# Written straight into the shared-memory matrix the core will display.
import numpy as np

BARS = np.array([[192, 192, 192], [192, 192, 0], [0, 192, 192], [0, 192, 0],
                 [192, 0, 192], [192, 0, 0], [0, 0, 192]], dtype=np.uint8)
BARS_HEIGHT = 0.66          # fraction of the frame
SQUARE_SIZE = 0.25          # fraction of the frame height
SQUARE_SPEED = 0.25         # frame widths per second


def render(frame, seconds, pixel_aspect=1.0):
    height, width, _ = frame.shape
    bars_rows = int(height * BARS_HEIGHT)

    bar_index = np.arange(width) * len(BARS) // width
    frame[:bars_rows] = BARS[bar_index]

    ramp = (np.arange(width) * 255 // max(width - 1, 1)).astype(np.uint8)
    frame[bars_rows:] = ramp[:, None]

    side_rows = max(int(height * SQUARE_SIZE), 1)
    side_cols = max(int(side_rows * pixel_aspect), 1)      # visually square
    travel = max(width - side_cols, 1)
    phase = (seconds * SQUARE_SPEED * width) % (2 * travel)
    left = int(phase if phase < travel else 2 * travel - phase)
    top = (height - side_rows) // 2
    frame[top:top + side_rows, left:left + side_cols] = 255
    frame[top + 1:top + side_rows - 1, left + 1:left + side_cols - 1] = 0
