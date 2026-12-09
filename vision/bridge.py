# Python side of the basi bridge. Mirrors core/src/bridge_proto.h:
# change both together and bump PROTOCOL_VERSION.
#
# The core hands us a shared memory fd and a SOCK_SEQPACKET control fd.
# Each request names a slot in shared memory; frame_view() returns that slot
# as a writable uint8 matrix, so whatever the pipeline writes there is read by
# the core without any copy:
#   photo mode (channels 3): (height, width, 3) RGB pixels
#   art mode   (channels 4): (rows, cols, 4) cells, each [ascii, r, g, b]
import mmap
import os
import socket
import struct

import numpy as np

import vision.exceptions as vx

PROTOCOL_VERSION = 9
MSG_HELLO = 1
MSG_REQUEST = 2
MSG_FRAME = 3
MSG_ERROR = 4
CHANNELS_PIXELS = 3
CHANNELS_CELLS = 4
FLAG_FILL = 1 << 0          # REQUEST, art (engine and raw): letter fill of flat cells
FLAG_RAW = 1 << 1           # REQUEST, art: classic luminance ramp (baseline)
FLAG_CLASSES = 1 << 2       # REQUEST, art: debug view of the cell classes
FLAG_LIGHT = 1 << 3         # REQUEST: automatic brightness / contrast (vision/light.py)
HELLO_MEDIA_FILE = 1 << 0   # HELLO: timed file, FRAME carries its media position
TEXT_MAX = 200

# native byte order, standard sizes, no padding: matches struct bridge_msg (72 bytes)
HEADER = struct.Struct("=8I5Q")


class Request:
    def __init__(self, fields):
        (self.type, self.seq, self.width, self.height, self.channels, aspect_x1000,
         self.flags, _, self.offset, self.capacity, self.shm_size, _, clock_ns) = fields
        # on-screen height / width of one matrix element (photo: pixel, art: cell)
        self.aspect = aspect_x1000 / 1000.0
        self.clock = clock_ns / 1e9         # core play clock in seconds, frozen while paused
        self.is_art = self.channels == CHANNELS_CELLS
        self.fill = bool(self.flags & FLAG_FILL)
        self.raw = bool(self.flags & FLAG_RAW)
        self.classes = bool(self.flags & FLAG_CLASSES)
        self.light = bool(self.flags & FLAG_LIGHT)


class Bridge:
    def __init__(self, shm_fd, ctl_fd):
        self.shm_fd = shm_fd
        self.sock = socket.socket(fileno=ctl_fd)
        self.mapping = None
        self.mapped_size = 0

    @classmethod
    def from_env(cls):
        shm_fd = os.environ.get("BASI_SHM_FD")
        ctl_fd = os.environ.get("BASI_CTL_FD")
        if shm_fd is None or ctl_fd is None:
            raise vx.BridgeNotAvailable("worker must be started by basi (BASI_*_FD missing)")
        return cls(int(shm_fd), int(ctl_fd))

    def hello(self, label, flags=0):
        self._send(MSG_HELLO, seq=PROTOCOL_VERSION, flags=flags, text=label)

    def error(self, text):
        self._send(MSG_ERROR, text=text)

    def wait_request(self):
        # Blocks until the core asks for a frame; None when the core closed the bridge.
        packet = self.sock.recv(HEADER.size + TEXT_MAX)
        if not packet:
            return None
        if len(packet) < HEADER.size:
            raise vx.BridgeProtocolError(f"short packet: {len(packet)} bytes")
        request = Request(HEADER.unpack_from(packet))
        if request.type != MSG_REQUEST:
            raise vx.BridgeProtocolError(f"unexpected message type {request.type}")
        if request.channels not in (CHANNELS_PIXELS, CHANNELS_CELLS):
            raise vx.BridgeProtocolError(f"unsupported channel count {request.channels}")
        if request.width * request.height * request.channels > request.capacity:
            raise vx.BridgeProtocolError("requested frame does not fit its slot")
        if request.shm_size > self.mapped_size:
            self._remap(request.shm_size)
        return request

    def frame_view(self, request):
        return np.ndarray((request.height, request.width, request.channels), dtype=np.uint8,
                          buffer=self.mapping, offset=request.offset)

    def submit(self, request, process_ns=0, media=0.0):
        # media: position (seconds) inside a media file of the frame served
        self._send(MSG_FRAME, seq=request.seq, width=request.width, height=request.height,
                   channels=request.channels, offset=request.offset, process_ns=process_ns,
                   clock_ns=int(media * 1e9))

    def close(self):
        self.sock.close()

    def _remap(self, size):
        # Old views keep the old mapping alive until they are dropped; it is
        # unmapped then, so the mapping is replaced, never closed explicitly.
        self.mapping = mmap.mmap(self.shm_fd, size, mmap.MAP_SHARED,
                                 mmap.PROT_READ | mmap.PROT_WRITE)
        self.mapped_size = size

    def _send(self, msg_type, seq=0, width=0, height=0, channels=0, flags=0, offset=0,
              process_ns=0, clock_ns=0, text=""):
        header = HEADER.pack(msg_type, seq, width, height, channels, 0, flags, 0,
                             offset, 0, 0, process_ns, clock_ns)
        self.sock.send(header + text.encode("utf-8", "replace")[:TEXT_MAX])
