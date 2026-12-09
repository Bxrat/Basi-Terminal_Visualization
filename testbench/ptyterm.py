# Runs basi in a pseudo terminal and replays its output through a minimal
# ANSI emulator (cursor moves, SGR colours, UTF-8 glyphs), so tests can read
# back exactly what a terminal would show: glyphs, fg/bg colours per cell.
import fcntl
import os
import pty
import re
import select
import signal
import struct
import termios
import time

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RELEASE = os.path.join(ROOT, "build", "basi")
DEBUG = os.path.join(ROOT, "build", "debug", "basi")
RESTORE = b"\x1b[?1049l"

ANSI16 = [(0, 0, 0), (205, 0, 0), (0, 205, 0), (205, 205, 0), (0, 0, 238), (205, 0, 205),
          (0, 205, 205), (229, 229, 229), (127, 127, 127), (255, 0, 0), (0, 255, 0),
          (255, 255, 0), (92, 92, 255), (255, 0, 255), (0, 255, 255), (255, 255, 255)]
CUBE = [0, 95, 135, 175, 215, 255]
DEFAULT_FG, DEFAULT_BG = (200, 200, 200), (0, 0, 0)
TOKEN = re.compile(rb"\x1b\[([0-9;?]*)([A-Za-z])|([\x00-\x7f]|[\xc0-\xff][\x80-\xbf]*)", re.S)


def xterm256(n):
    if n < 16:
        return ANSI16[n]
    if n < 232:
        n -= 16
        return (CUBE[n // 36], CUBE[n // 6 % 6], CUBE[n % 6])
    v = 8 + 10 * (n - 232)
    return (v, v, v)


class Screen:
    def __init__(self, rows, cols):
        self.rows, self.cols = rows, cols
        self.glyph = np.full((rows, cols), " ", dtype=object)
        self.fg = np.zeros((rows, cols, 3), np.uint8)
        self.bg = np.zeros((rows, cols, 3), np.uint8)
        self.fg[:] = DEFAULT_FG
        self.x = self.y = 0
        self.cur_fg, self.cur_bg, self.reverse = DEFAULT_FG, DEFAULT_BG, False
        self.pending = b""
        # Linux console (TERM=linux), as drivers/tty/vt/vt.c does it: 90-97 turn
        # bold (intensity) on and 100-107 blink on; both stay until 0 / 22 / 25,
        # and while on, the 8 normal colours are shown bright (index + 8)
        self.linux_vt = getattr(self, "linux_vt", False)
        self.bold = self.blink = False
        self.fg_index = self.bg_index = None

    def _show16(self):
        if self.fg_index is not None:
            self.cur_fg = ANSI16[self.fg_index | (8 if self.linux_vt and self.bold else 0)]
        if self.bg_index is not None:
            self.cur_bg = ANSI16[self.bg_index | (8 if self.linux_vt and self.blink else 0)]

    def resize(self, rows, cols):
        self.__init__(rows, cols)

    def feed(self, data):
        data = self.pending + data
        cut = data.rfind(b"\x1b")             # an escape split across reads waits for the rest
        if cut != -1 and not re.match(rb"\x1b\[[0-9;?]*[A-Za-z]", data[cut:]):
            data, self.pending = data[:cut], data[cut:]
        else:
            self.pending = b""
        for m in TOKEN.finditer(data):
            if m.group(2):
                self._csi(m.group(1).decode(), m.group(2).decode())
            else:
                self._put(m.group(3))

    def _csi(self, params, final):
        if params.startswith("?"):
            return
        nums = [int(v) if v else 0 for v in params.split(";")] if params else [0]
        if final == "H":
            self.y = max(nums[0], 1) - 1
            self.x = (max(nums[1], 1) - 1) if len(nums) > 1 else 0
        elif final == "J":
            self.glyph[:] = " "
            self.fg[:] = DEFAULT_FG
            self.bg[:] = DEFAULT_BG
        elif final == "m":
            self._sgr(nums)

    def _sgr(self, nums):
        i = 0
        while i < len(nums):
            n = nums[i]
            if n == 0:
                self.cur_fg, self.cur_bg, self.reverse = DEFAULT_FG, DEFAULT_BG, False
                self.bold = self.blink = False
                self.fg_index = self.bg_index = None
            elif n in (1, 22, 5, 25):
                if n in (1, 22):
                    self.bold = n == 1
                else:
                    self.blink = n == 5
                self._show16()
            elif n == 7:
                self.reverse = True
            elif n == 39:
                self.cur_fg, self.fg_index = DEFAULT_FG, None
            elif n == 49:
                self.cur_bg, self.bg_index = DEFAULT_BG, None
            elif 30 <= n <= 37:
                self.fg_index = n - 30
                self._show16()
            elif 90 <= n <= 97:
                self.fg_index = n - 82
                self.bold = self.bold or self.linux_vt
                self._show16()
            elif 40 <= n <= 47:
                self.bg_index = n - 40
                self._show16()
            elif 100 <= n <= 107:
                self.bg_index = n - 92
                self.blink = self.blink or self.linux_vt
                self._show16()
            elif n in (38, 48):
                if nums[i + 1] == 2:
                    color = tuple(nums[i + 2:i + 5])
                    i += 4
                else:
                    color = xterm256(nums[i + 2])
                    i += 2
                if n == 38:
                    self.cur_fg, self.fg_index = color, None
                else:
                    self.cur_bg, self.bg_index = color, None
            i += 1

    def _put(self, raw):
        if raw[0] < 0x20:
            return
        if 0 <= self.y < self.rows and 0 <= self.x < self.cols:
            self.glyph[self.y, self.x] = raw.decode(errors="replace")
            fg, bg = (self.cur_bg, self.cur_fg) if self.reverse else (self.cur_fg, self.cur_bg)
            self.fg[self.y, self.x] = fg
            self.bg[self.y, self.x] = bg
        self.x += 1

    def text(self, rows=None):
        return ["".join(line) for line in self.glyph[:rows]]


class Session:
    # basi in a pty: send keys, resize, pump output into a Screen.
    def __init__(self, args, rows=40, cols=120, binary=RELEASE, env=None):
        self.screen = Screen(rows, cols)
        self.screen.linux_vt = (env or {}).get("TERM") == "linux"
        self.raw = bytearray()
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            os.environ.update(TERM="xterm-256color", COLORTERM="truecolor",
                              LANG="C.UTF-8", LC_ALL="C.UTF-8")   # present on every glibc system
            os.environ.update(env or {})
            os.chdir(ROOT)
            os.execv(binary, [binary] + list(args))
        self.resize(rows, cols)
        self.status = None

    def resize(self, rows, cols):
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        self.screen.resize(rows, cols)
        os.kill(self.pid, signal.SIGWINCH)

    def pump(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            try:
                if select.select([self.fd], [], [], 0.02)[0]:
                    chunk = os.read(self.fd, 1 << 20)
                    self.raw.extend(chunk)
                    self.screen.feed(chunk)
            except OSError:
                return

    def send(self, keys, wait=0.2):
        os.write(self.fd, keys)
        self.pump(wait)

    def signal(self, sig):
        os.kill(self.pid, sig)

    def finish(self, quit_key=b"q", timeout=10.0):
        # Quit (if still running) and keep draining until the process exits.
        if quit_key:
            try:
                os.write(self.fd, quit_key)
            except OSError:
                pass
        end = time.time() + timeout
        while time.time() < end:
            self.pump(0.1)
            done, status = os.waitpid(self.pid, os.WNOHANG)
            if done:
                self.pump(0.2)
                self.status = os.waitstatus_to_exitcode(status)
                return self.status
        os.kill(self.pid, signal.SIGKILL)
        os.waitpid(self.pid, 0)
        self.status = "killed (timeout)"
        return self.status

    def after_exit(self):
        # what basi printed after restoring the terminal (errors, --stats)
        return bytes(self.raw).split(RESTORE)[-1].decode(errors="replace").replace("\r", "").strip()

    def restored(self):
        return RESTORE in self.raw


def worker_processes():
    # real worker processes only (ps lists argv; our own shell lines are excluded)
    out = os.popen("ps -eo args=").read().splitlines()
    return [line for line in out if line.split()[1:3] == ["-m", "vision.worker"]] if out else []
