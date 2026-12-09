# Video sound: is the player started / stopped / restarted at the right media
# position, and never under SSH? The player runs with SDL's dummy audio driver,
# so nothing is heard. Positions are read from the player's command line (-ss).
# Usage: .venv/bin/python testbench/audio_check.py [release|debug] [loop_video]
#   loop_video: a short video with an audio track (default: 3 s, made with ffmpeg)
import os
import signal
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import testbench.ptyterm as pt  # noqa: E402

VIDEO = "test_datas/a.mp4"
AUDIO_COLS = 140                # the sound label sits right of the status bar: at 120
                                # columns the "raw+fill" label leaves no room for it
IMAGE = "test_datas/classical.jpg"
QUIET = {"SDL_AUDIODRIVER": "dummy"}
TOLERANCE = 0.25        # seconds between expected and actual -ss
LOOP_SECONDS = 3


def players():
    # (pid, ppid, start position, atrim start) of every running ffplay started
    # by basi; atrim must equal -ss: -ss alone lands on the keyframe before
    # the position, seconds early (docs/actions_taken.txt #032)
    out = subprocess.run(["ps", "-eo", "pid=,ppid=,args="], capture_output=True, text=True).stdout
    found = []
    for line in out.splitlines():
        pid, ppid, args = line.split(None, 2)
        words = args.split()
        if words and os.path.basename(words[0]) == "ffplay" and "-nodisp" in words:
            trim = next((w for w in words if w.startswith("atrim=start=")), None)
            found.append((int(pid), int(ppid), float(words[words.index("-ss") + 1]),
                          float(trim.split("=")[2]) if trim else None))
    return found


def mine(session):
    return [p for p in players() if p[1] == session.pid]


def status(session):
    return "".join(session.screen.glyph[-1])


def report(name, ok, detail=""):
    print(f"  [{'ok' if ok else 'FAIL'}] {name}{(' - ' + detail) if detail else ''}")
    return ok


def make_loop_video(folder):
    path = os.path.join(folder, "loop.mp4")
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i",
                    f"testsrc=size=320x240:rate=30:d={LOOP_SECONDS}", "-f", "lavfi", "-i",
                    f"sine=frequency=440:d={LOOP_SECONDS}", "-shortest", "-c:v", "libx264",
                    "-c:a", "aac", path], check=True)
    return path


def local_playback(binary):
    print("local session: start, pause, resume, mute")
    s = pt.Session(cols=AUDIO_COLS, args=["--stats", VIDEO], binary=binary, env=QUIET)
    results = []
    s.pump(1.5)
    found = mine(s)
    results.append(report("player started at the beginning", len(found) == 1 and found[0][2] < TOLERANCE,
                          f"{found}"))
    results.append(report("status shows snd", "snd" in status(s)))
    s.pump(1.0)
    s.send(b" ", 0.3)                                   # pause
    results.append(report("pause stops the player", not mine(s)))
    s.pump(1.0)                                         # paused time must not count
    s.send(b" ", 0.3)                                   # resume
    found = mine(s)
    # ~2.5 s of playback minus worker start-up (~0.3 s) before the first frame
    ok = len(found) == 1 and 1.8 < found[0][2] < 2.8
    results.append(report("resume restarts at the paused position", ok, f"{found}"))
    results.append(report("resume: audio trimmed to exactly that position (atrim = -ss)",
                          len(found) == 1 and found[0][3] == found[0][2], f"{found}"))
    s.send(b"s", 0.3)
    results.append(report("s mutes (player gone, status mute)", not mine(s) and "mute" in status(s)))
    s.pump(0.5)
    s.send(b"s", 0.3)
    found = mine(s)
    results.append(report("s again: player back, position moved on", len(found) == 1
                          and found[0][2] > 2.2, f"{found}"))
    s.pump(0.5)
    results.append(report("no restarts while playing in sync", len(mine(s)) == 1
                          and mine(s)[0][0] == found[0][0]))
    code = s.finish()
    results.append(report("quit: player gone", code == 0 and not mine(s) and s.restored()))
    print("    " + "\n    ".join(s.after_exit().splitlines()[-2:]))
    return all(results)


def loop_restart(binary, video):
    print(f"loop: a {LOOP_SECONDS} s video restarts its sound at the start")
    s = pt.Session(cols=AUDIO_COLS, args=[video], binary=binary, env=QUIET)
    s.pump(1.0)
    first = mine(s)
    s.pump(LOOP_SECONDS + 0.2)
    second = mine(s)
    ok = (len(first) == 1 and len(second) == 1 and first[0][0] != second[0][0]
          and second[0][2] < 1.0)
    result = report("player restarted near 0 after the loop", ok, f"before {first}, after {second}")
    s.finish()
    return result


def ssh_session(binary):
    print("ssh session: no sound at all")
    s = pt.Session(cols=AUDIO_COLS, args=["--stats", VIDEO], binary=binary,
                   env=dict(QUIET, SSH_CONNECTION="10.0.0.2 50000 10.0.0.1 22"))
    s.pump(1.5)
    results = [report("no player", not mine(s))]
    s.send(b"s", 0.5)
    results.append(report("s does nothing", not mine(s)))
    results.append(report("no sound label in status", "snd" not in status(s) and "mute" not in status(s)))
    s.finish()
    results.append(report("stats say off", "off (ssh session)" in s.after_exit()))
    return all(results)


def edge_cases(binary):
    print("edge cases")
    results = []
    s = pt.Session(cols=AUDIO_COLS, args=[IMAGE], binary=binary, env=QUIET)
    s.pump(1.0)
    results.append(report("image: no player, no label", not mine(s) and "snd" not in status(s)))
    s.finish()

    s = pt.Session(cols=AUDIO_COLS, args=["--mute", VIDEO], binary=binary, env=QUIET)
    s.pump(1.0)
    results.append(report("--mute: no player until s", not mine(s) and "mute" in status(s)))
    s.finish()

    venv_bin = os.path.join(pt.ROOT, ".venv", "bin")
    s = pt.Session(cols=AUDIO_COLS, args=[VIDEO], binary=binary, env=dict(QUIET, PATH=venv_bin))
    s.pump(1.5)
    results.append(report("player missing: video plays, status says so",
                          not mine(s) and "no ffplay" in status(s), status(s).split("│")[-1].strip()))
    s.finish()

    s = pt.Session(cols=AUDIO_COLS, args=[VIDEO], binary=binary, env=QUIET)
    s.pump(1.5)
    player = mine(s)
    s.signal(signal.SIGKILL)
    s.finish(quit_key=None)
    time.sleep(0.3)
    gone = player and all(p[0] not in [q[0] for q in players()] for p in player)
    results.append(report("basi SIGKILLed: player dies with it", bool(gone), f"{player}"))
    time.sleep(0.5)             # the worker leaves on its own (socket EOF)
    return all(results)


def main(kind, loop_video=None):
    binary = pt.DEBUG if kind == "debug" else pt.RELEASE
    print(f"binary: {binary}")
    with tempfile.TemporaryDirectory() as folder:
        video = loop_video or make_loop_video(folder)
        oks = [local_playback(binary), loop_restart(binary, video), ssh_session(binary),
               edge_cases(binary)]
    left = players() + [(w,) for w in pt.worker_processes()]
    oks.append(report("nothing left running", not left, f"{left}"))
    return 0 if all(oks) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else "release",
                  sys.argv[2] if len(sys.argv) > 2 else None))
