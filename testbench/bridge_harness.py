# Plays the C core's role to test vision/ (bridge + worker) without the core.
# Usage: .venv/bin/python testbench/bridge_harness.py [source]
import mmap
import os
import socket
import struct
import subprocess
import sys
import time

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PYTHON = os.path.join(ROOT, ".venv", "bin", "python")
HEADER = struct.Struct("=8I5Q")         # must match core/src/bridge_proto.h
MSG_HELLO, MSG_REQUEST, MSG_FRAME, MSG_ERROR = 1, 2, 3, 4
FLAG_FILL = 1


def spawn(source):
    shm_fd = os.memfd_create("harness")
    core, worker = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    env = dict(os.environ, PYTHONPATH=ROOT, BASI_SHM_FD=str(shm_fd), BASI_CTL_FD=str(worker.fileno()))
    proc = subprocess.Popen([PYTHON, "-m", "vision.worker", source], env=env,
                            pass_fds=(shm_fd, worker.fileno()), stderr=subprocess.PIPE)
    worker.close()
    return proc, core, shm_fd


def receive(core):
    packet = core.recv(HEADER.size + 200)
    if not packet:
        return None, ""
    return HEADER.unpack_from(packet), packet[HEADER.size:].decode(errors="replace")


def request(core, seq, width, height, channels, aspect, flags, offset, capacity, shm_size, clock):
    core.send(HEADER.pack(MSG_REQUEST, seq, width, height, channels, int(aspect * 1000), flags, 0,
                          offset, capacity, shm_size, 0, int(clock * 1e9)))
    return receive(core)


def main(source):
    proc, core, shm_fd = spawn(source)
    hello, label = receive(core)
    print(f"hello: type={hello[0]} version={hello[1]} label={label!r}")
    capacity = 4 << 20
    os.ftruncate(shm_fd, 2 * capacity)
    view = mmap.mmap(shm_fd, 2 * capacity, mmap.MAP_SHARED, mmap.PROT_READ)

    cases = [  # (name, width, height, channels, aspect, flags)
        ("photo half 120x78", 120, 78, 3, 1.0, 0),
        ("art 120x39", 120, 39, 4, 2.0, 0),
        ("art 120x39 same (cached)", 120, 39, 4, 2.0, 0),
        ("art 120x39 fill", 120, 39, 4, 2.0, FLAG_FILL),
        ("art 80x24 (resize)", 80, 24, 4, 2.0, 0),
        ("art 240x67 (grow)", 240, 67, 4, 2.0, 0),
    ]
    for seq, (name, width, height, channels, aspect, flags) in enumerate(cases, start=1):
        slot = seq % 2
        t0 = time.perf_counter()
        msg, _ = request(core, seq, width, height, channels, aspect, flags,
                         slot * capacity, capacity, 2 * capacity, 1.0)
        rtt = (time.perf_counter() - t0) * 1e3
        ok = (msg[0] == MSG_FRAME and msg[1] == seq and msg[2] == width and msg[3] == height
              and msg[4] == channels and msg[8] == slot * capacity)
        matrix = np.frombuffer(view, np.uint8, width * height * channels, slot * capacity)
        matrix = matrix.reshape(height, width, channels)
        detail = ""
        if channels == 4:
            glyphs = matrix[..., 0]
            printable = bool(((glyphs >= 0x20) & (glyphs <= 0x7E)).all())
            detail = f"ascii-only={printable} distinct={sorted(set(bytes(glyphs.ravel()).decode()))}"
        print(f"{name:26s} reply-ok={ok} rtt={rtt:6.2f} ms worker={msg[11] / 1e6:6.2f} ms {detail}")
        if channels == 4 and width == 120:
            for line in matrix[::3, ::2, 0][:13]:
                print("    " + bytes(line).decode())
        del matrix
    core.close()
    print("worker exit on EOF:", proc.wait(timeout=5))


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "test_datas", "classical.jpg"))
