# Frame sources. Every source returns full resolution RGB uint8 (h, w, 3)
# matrices; fitting to the terminal happens later, the same way for all.
#   read(clock) -> frame for the core's play clock (seconds, frozen while paused)
#   version     -> changes whenever read() returns a different frame
#   label       -> short name for the status bar
# Live sources (camera, screen) follow the core's clock too: while the clock
# stands still (paused) they keep returning the frame on screen.
import os
import threading
import time

import cv2
import numpy as np

import vision.exceptions as vx
import vision.test_pattern as tp

TEST_PATTERN_SIZE = (480, 640)      # rows, cols
LABEL_NAME_MAX = 32                 # characters of the file name shown in the label
DEFAULT_VIDEO_FPS = 30.0            # when the container does not report a usable rate
MAX_VIDEO_FPS = 1000.0
SEEK_AHEAD_FRAMES = 60              # further than this: seek instead of decoding through
CAMERA_SIZE = (1280, 720)           # requested camera mode (width, height); the driver
                                    # picks the nearest one it has
CAMERA_FPS = 30
CAMERA_FIRST_FRAME_S = 5.0          # opening: wait this long for the first frame
CAMERA_LOST_S = 2.0                 # running: no frame for this long -> camera lost


def short_name(path, limit=LABEL_NAME_MAX):
    name = os.path.basename(path)
    return name if len(name) <= limit else name[:limit - 1] + "~"


# Every source: read(clock) -> RGB frame, version, label, media_file.
# media_file: a timed file whose position media_time(clock) the core may
# follow with its own audio player (HELLO flag).
class TestPatternSource:
    media_file = False

    def __init__(self):
        self.label = "py:test"
        self.frame = np.zeros(TEST_PATTERN_SIZE + (3,), dtype=np.uint8)
        self.version = 0

    def read(self, clock):
        tp.render(self.frame, clock)
        self.version += 1
        return self.frame


class ImageSource:
    media_file = False

    def __init__(self, path, image):
        self.frame = cv2.cvtColor(image, cv2.COLOR_BGR2RGB)
        height, width, _ = self.frame.shape
        self.label = f"img:{short_name(path)} {width}x{height}"
        self.version = 0

    def read(self, clock):
        return self.frame


class VideoSource:
    # Plays on the core's clock: frame index = clock * fps, looping at the end.
    # Faster display -> same frame again (version unchanged, nothing re-fitted);
    # slower display -> frames are skipped with grab() (no colour conversion).
    media_file = True

    def __init__(self, path, capture):
        self.capture = capture
        fps = capture.get(cv2.CAP_PROP_FPS)
        self.fps = fps if 0 < fps <= MAX_VIDEO_FPS else DEFAULT_VIDEO_FPS
        count = int(capture.get(cv2.CAP_PROP_FRAME_COUNT))
        self.frame_count = count if count > 0 else None     # learned at the end if unknown
        self.index = -1                                     # index of the frame in self.frame
        self.frame = None
        self.version = 0
        if not self._decode_next():
            raise vx.SourceNotSupported(f"video has no decodable frames: {path}")
        height, width, _ = self.frame.shape
        self.label = f"vid:{short_name(path)} {width}x{height} {self.fps:g}fps"

    def read(self, clock):
        target = int(clock * self.fps)
        if self.frame_count:
            target %= self.frame_count
        if target == self.index:
            return self.frame
        if target < self.index or target - self.index > SEEK_AHEAD_FRAMES:
            self._seek(target)
        if not self._advance_to(target):
            # end of stream before the target: the real length is known now
            # (the container's frame count may be missing or too large), loop
            reached = self.index + 1
            if self.frame_count is None or reached < self.frame_count:
                self.frame_count = max(reached, 1)
            self._seek(target % self.frame_count)
            if not self._advance_to(target % self.frame_count):
                raise vx.SourceNotSupported("video stopped decoding after seeking back")
        return self.frame

    def media_time(self, clock):
        # position inside the file (seconds) for a play clock; wraps like read()
        if self.frame_count:
            return clock % (self.frame_count / self.fps)
        return clock

    def _seek(self, target):
        self.capture.set(cv2.CAP_PROP_POS_FRAMES, target)
        self.index = target - 1

    def _advance_to(self, target):
        # skip without colour conversion, decode only the frame we show
        while self.index < target - 1:
            if not self.capture.grab():
                return False
            self.index += 1
        return self._decode_next()

    def _decode_next(self):
        ok, bgr = self.capture.read()
        if not ok:
            return False
        if self.frame is None or self.frame.shape != bgr.shape:
            self.frame = np.empty_like(bgr)
        cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB, dst=self.frame)
        self.index += 1
        self.version += 1
        return True


class CameraSource:
    # V4L2 camera (/dev/videoN). A reader thread takes every frame the camera
    # delivers and keeps only the newest one, so a slow consumer never builds
    # a queue (the picture is always current) and read() never waits for the
    # camera. MJPG is requested: USB 2.0 cameras give their large modes only
    # compressed. Exposure is left on the camera's automatic: in dim light it
    # lengthens the exposure and lowers its own frame rate (measured: 15.5 fps
    # automatic, 30 fps with manual exposure, docs/actions_taken.txt #024).
    media_file = False

    def __init__(self, device):
        capture = cv2.VideoCapture(device, cv2.CAP_V4L2)
        if not capture.isOpened():
            # V4L2 lets one program stream at a time: busy is the usual cause
            raise vx.SourceNotSupported(f"cannot open camera: {device} "
                                        "(busy? another program may be using it)")
        capture.set(cv2.CAP_PROP_FOURCC, cv2.VideoWriter_fourcc(*"MJPG"))
        capture.set(cv2.CAP_PROP_FRAME_WIDTH, CAMERA_SIZE[0])
        capture.set(cv2.CAP_PROP_FRAME_HEIGHT, CAMERA_SIZE[1])
        capture.set(cv2.CAP_PROP_FPS, CAMERA_FPS)
        self.capture = capture
        self.device = device
        self.lock = threading.Lock()
        self.newest = None              # newest RGB frame from the reader thread
        self.newest_count = 0           # frames delivered so far
        self.last_frame_time = time.monotonic()
        self.failed = None              # why the reader stopped, if it did
        self.frame = None               # the frame read() returns now
        self.version = 0
        self.clock = None
        threading.Thread(target=self._reader, name="camera", daemon=True).start()
        deadline = time.monotonic() + CAMERA_FIRST_FRAME_S
        while self.newest is None:
            if self.failed or time.monotonic() > deadline:
                raise vx.SourceNotSupported(f"camera gives no frames: {device}")
            time.sleep(0.01)
        height, width, _ = self.newest.shape
        self.label = f"cam:{os.path.basename(str(device))} {width}x{height}"

    def _reader(self):
        while True:
            ok, bgr = self.capture.read()
            if not ok:
                if time.monotonic() - self.last_frame_time > CAMERA_LOST_S:
                    self.failed = "no frames"
                    self.capture.release()
                    return
                time.sleep(0.01)
                continue
            rgb = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)
            with self.lock:
                self.newest = rgb
                self.newest_count += 1
                self.last_frame_time = time.monotonic()

    def read(self, clock):
        if clock == self.clock and self.frame is not None:
            return self.frame                       # paused: keep the frame
        self.clock = clock
        if self.failed or time.monotonic() - self.last_frame_time > CAMERA_LOST_S:
            raise vx.SourceLost(f"camera stopped delivering frames: {self.device}")
        with self.lock:
            newest, count = self.newest, self.newest_count
        if count != self.version:                   # a new frame since the last read
            self.frame = newest
            self.version = count
        return self.frame


class ScreenSource:
    # X11 desktop through mss (XGetImage / XShm). A grab costs ~4 ms at
    # 1920x1080, so it happens in read(), only when the clock moved; the
    # version changes only when the screen did, so a still desktop is not
    # processed or sent again. Wayland and the bare console (no X server)
    # are not supported (docs/actions_taken.txt #010).
    media_file = False

    def __init__(self, monitor):
        if not os.environ.get("DISPLAY"):
            raise vx.SourceNotSupported("screen capture needs an X11 session (DISPLAY is not set)")
        if os.environ.get("XDG_SESSION_TYPE") == "wayland":
            raise vx.SourceNotSupported("screen capture works on X11 only, this session is Wayland")
        import mss                                  # only needed for this source
        self.grabber = mss.MSS() if hasattr(mss, "MSS") else mss.mss()
        monitors = self.grabber.monitors            # [all screens, screen 1, screen 2, ...]
        if not 1 <= monitor < len(monitors):
            raise vx.SourceNotFound(f"no screen {monitor} (screens: 1-{len(monitors) - 1})")
        self.monitor = monitors[monitor]
        self.raw = None                             # last grab, BGRA, to spot changes
        self.frame = None
        self.version = 0
        self.clock = None
        self._grab()
        self.label = f"scr:{monitor} {self.monitor['width']}x{self.monitor['height']}"

    def _grab(self):
        raw = np.asarray(self.grabber.grab(self.monitor))
        if self.raw is not None and np.array_equal(raw, self.raw):
            return                                  # nothing changed on screen
        self.raw = raw
        self.frame = cv2.cvtColor(raw, cv2.COLOR_BGRA2RGB)
        self.version += 1

    def read(self, clock):
        if clock != self.clock:
            self.clock = clock
            self._grab()
        return self.frame


def live_source(spec):
    # cam, cam:N, /dev/videoN, screen, screen:N -> source, or None
    if spec == "cam" or spec.startswith("cam:"):
        index = spec[4:] or "0"
        if not index.isdigit():
            raise vx.SourceNotFound(f"camera number expected: {spec}")
        device = f"/dev/video{index}"
    elif spec.startswith("/dev/video"):
        device = spec
    elif spec == "screen" or spec.startswith("screen:"):
        number = spec[7:] or "1"
        if not number.isdigit():
            raise vx.SourceNotFound(f"screen number expected: {spec}")
        return ScreenSource(int(number))
    else:
        return None
    if not os.path.exists(device):
        raise vx.SourceNotFound(f"no such camera: {device}")
    if not os.access(device, os.R_OK | os.W_OK):
        raise vx.SourceNotSupported(f"no permission for {device} (user not in the 'video' group?)")
    return CameraSource(device)


def open_source(spec):
    if spec == "test":
        return TestPatternSource()
    live = live_source(spec)
    if live is not None:
        return live
    if not os.path.exists(spec):
        raise vx.SourceNotFound(f"no such file: {spec}")
    if os.path.isdir(spec):
        raise vx.SourceNotSupported(f"is a directory: {spec}")
    # decided by content, not by extension; images first because the video
    # backend also opens still images as one-frame "videos"
    image = cv2.imread(spec, cv2.IMREAD_COLOR)
    if image is not None:
        return ImageSource(spec, image)
    capture = cv2.VideoCapture(spec)
    if capture.isOpened():
        return VideoSource(spec, capture)
    raise vx.SourceNotSupported(f"cannot decode as an image or a video: {spec}")
