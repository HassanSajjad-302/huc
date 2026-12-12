"""Compile the playable example and drive it through a real Linux PTY."""

import fcntl
import os
from pathlib import Path
import re
import select
import signal
import struct
import subprocess
import sys
import tempfile
import termios
import time

here = Path(__file__).resolve().parent
example = here.parents[1] / "examples" / "glowtide"


def terminal(binary, interrupt):
    reader, tty = os.openpty()

    def resize(cols, rows):
        fcntl.ioctl(tty, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))

    def until(token):
        deadline = time.monotonic() + 5
        data = bytearray()
        while token not in data:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([reader], [], [], remaining)[0]:
                raise RuntimeError(f"PTY timed out looking for {token!r}")
            data.extend(os.read(reader, 65536))
        return data

    resize(80, 24)
    saved = termios.tcgetattr(tty)
    env = dict(os.environ, GLOWTIDE_SEED="12345", GLOWTIDE_COLOR="24")
    game = subprocess.Popen([binary], stdin=tty, stdout=tty, stderr=tty, env=env)
    try:
        title = until(b"Field guide")
        assert b"\x1b[?1049h" in title and b"\x1b[?25l" in title
        assert "▀".encode() in title
        if interrupt:
            game.send_signal(signal.SIGINT)
        else:
            os.write(reader, b"h")
            until(b"F I E L D")
            os.write(reader, b"\r")
            until(b"Dive in")
            os.write(reader, b"\r")
            until(b"Kelp Gardens")
            os.write(reader, b"\x1b[C")
            until(b"AMBER")
            resize(55, 18)
            until(b"Glowtide needs")
            resize(110, 32)
            until(b"P A U S E D")
            os.write(reader, b"p")
            until(b"Move")
            os.write(reader, b"q")
        end = until(b"\x1b[?1049l")
        assert b"\x1b[?25h" in end
        assert game.wait(timeout=5) == 0
        assert saved == termios.tcgetattr(tty)
    finally:
        if game.poll() is None:
            game.kill()
            game.wait()
        os.close(tty)
        os.close(reader)


def build(source, level, directory):
    subprocess.run([sys.argv[1], "build", source, "--import-root", example, "-Wall", "-Werror",
                    level, "--out-dir", directory], check=True)
    return directory / "bin" / source.stem


def visibility(binary):
    env = dict(os.environ, NO_COLOR="1", GLOWTIDE_COLOR="")
    output = subprocess.check_output([binary], env=env, timeout=5)
    frames = output.split(b"\x1b[2J")[1:]
    assert len(frames) == 11
    for i, raw in enumerate(frames):
        cells = re.sub(rb"\x1b\[[0-9;]+[mH]", b"", raw)
        assert len(cells) == 80 * 24
        # The nose is in column 15. A second amber symbol must be
        # visible to its right for all eleven ticks of the beat.
        center = cells[12 * 80:13 * 80]
        assert center[15:16] == b"o" and b"o" in center[16:22], (i, center)


with tempfile.TemporaryDirectory(prefix="glowtide-", dir=sys.argv[2]) as tmp:
    directory = Path(tmp)
    scores = []
    for level in ("-O0", "-O2"):
        replay = build(here / "replay.huc0", level, directory)
        scores.append(subprocess.check_output([replay], timeout=10))
    assert scores[0] == scores[1], scores
    print(scores[0].decode().strip())
    visibility(build(here / "visibility.huc0", "-O2", directory))
    binary = build(example / "glowtide.huc0", "-O2", directory)
    terminal(binary, False)
    terminal(binary, True)
