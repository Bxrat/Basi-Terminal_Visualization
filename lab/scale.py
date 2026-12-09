# Fits a full resolution RGB image into a target matrix.
# Target pixels need not be square: pixel_aspect = on-screen pixel height /
# width (1.0 for half blocks, 2.0 for one-pixel-per-cell ascii), so the image
# is scaled in "visual" units and then squeezed vertically by the aspect.
import cv2
import numpy as np


def fit_size(image_width, image_height, frame_width, frame_height, pixel_aspect=1.0):
    scale = min(frame_width / image_width, frame_height * pixel_aspect / image_height)
    width = max(1, min(frame_width, round(image_width * scale)))
    height = max(1, min(frame_height, round(image_height * scale / pixel_aspect)))
    return width, height


def fit_into(image, frame, pixel_aspect=1.0):
    # Letterboxed resize of image into frame (both (h, w, 3) uint8); returns the
    # (x, y, width, height) region the image occupies.
    frame_height, frame_width, _ = frame.shape
    image_height, image_width, _ = image.shape
    width, height = fit_size(image_width, image_height, frame_width, frame_height, pixel_aspect)
    shrinking = width < image_width or height < image_height
    resized = cv2.resize(image, (width, height),
                         interpolation=cv2.INTER_AREA if shrinking else cv2.INTER_LINEAR)
    x = (frame_width - width) // 2
    y = (frame_height - height) // 2
    frame[:] = 0
    frame[y:y + height, x:x + width] = resized
    return x, y, width, height


class FitCache:
    # Resizes only when the image or the target changes (static images, repeated
    # video frames); otherwise the previous result is reused.
    def __init__(self):
        self.key = None
        self.fitted = None
        self.region = None      # (x, y, width, height) the image occupies in fitted

    def get(self, image, image_version, height, width, pixel_aspect=1.0):
        key = (image_version, height, width, pixel_aspect)
        if key != self.key:
            self.fitted = np.empty((height, width, 3), dtype=np.uint8)
            self.region = fit_into(image, self.fitted, pixel_aspect)
            self.key = key
        return self.fitted

    def fill(self, image, image_version, frame, pixel_aspect=1.0):
        frame[:] = self.get(image, image_version, frame.shape[0], frame.shape[1], pixel_aspect)
