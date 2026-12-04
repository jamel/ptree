"""Shared helpers for ptree integration tests."""
import fcntl
import os
import pty
import select
import struct
import subprocess
import sys
import sysconfig
import termios
import time
from pathlib import Path


SYNC_BEGIN = b"\x1b[?2026h"
SYNC_END = b"\x1b[?2026l"
HIDE_CURSOR = b"\x1b[?25l"
SHOW_CURSOR = b"\x1b[?25h"
HOME = b"\x1b[H"
EL = b"\x1b[K"
ED = b"\x1b[J"
BUILD = Path(__file__).resolve().parent.parent / "build"
PTREE = str(BUILD / "ptree")
TESTS = BUILD / "tests"
SLEEP = str(TESTS / "sleep")


def python_binary():
    # Framework builds on macOS re-exec Python.app, which changes a child's
    # argv[0]; its binary keeps argv as given.
    framework = sysconfig.get_config_var("PYTHONFRAMEWORK")
    if sys.platform == "darwin" and framework:
        app = os.path.join(sys.base_prefix, "Resources", "Python.app", "Contents",
                           "MacOS", framework)
        if os.path.exists(app):
            return app
    return sys.executable


PYTHON = python_binary()


class Watch:
    def __init__(self, case, args, terminal=False, rows=24, cols=80, env=None,
                 preexec_fn=None):
        self.buffer = b""
        self.terminal = terminal
        if terminal:
            self.fd, slave = pty.openpty()
            fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
            self.proc = subprocess.Popen([PTREE, *args], stdout=slave,
                                         stderr=subprocess.PIPE, env=env,
                                         preexec_fn=preexec_fn)
            os.close(slave)
        else:
            self.proc = subprocess.Popen([PTREE, *args], stdout=subprocess.PIPE,
                                         stderr=subprocess.PIPE, env=env,
                                         preexec_fn=preexec_fn)
            self.fd = self.proc.stdout.fileno()
        case.addCleanup(self.close)

    def close(self):
        if self.proc.poll() is None:
            self.proc.terminate()
        self.proc.wait(timeout=2)
        if self.terminal:
            os.close(self.fd)
        else:
            self.proc.stdout.close()
        self.proc.stderr.close()

    def read_until(self, marker, timeout=3):
        deadline = time.monotonic() + timeout
        while marker not in self.buffer:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([self.fd], [], [], remaining)[0]:
                raise AssertionError(f"timed out waiting for {marker!r}: {self.buffer!r}")
            try:
                chunk = os.read(self.fd, 65536)
            except OSError:
                chunk = b""
            if not chunk:
                raise AssertionError(f"watch exited: {self.proc.stderr.read()!r}")
            self.buffer += chunk
        end = self.buffer.index(marker) + len(marker)
        result, self.buffer = self.buffer[:end], self.buffer[end:]
        return result

    def read_to_end(self, timeout=3):
        """Return the rest of the output, once ptree has closed it."""
        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([self.fd], [], [], remaining)[0]:
                raise AssertionError(f"timed out waiting for the end: {self.buffer[-200:]!r}")
            try:
                chunk = os.read(self.fd, 65536)
            except OSError:
                # A terminal whose last writer has closed it fails the read.
                chunk = b""
            if not chunk:
                break
            self.buffer += chunk
        result, self.buffer = self.buffer, b""
        return result

    def frame(self):
        """Return the next whole frame on the terminal, after its cursor home."""
        self.read_until(SYNC_BEGIN)
        frame = self.read_until(SYNC_END)[:-len(SYNC_END)]
        if not frame.startswith(HOME):
            raise AssertionError(f"frame doesn't start at home: {frame!r}")
        return frame[len(HOME):]

    def screen(self):
        """Return the next frame's text, without the sequences that erase what
        it leaves uncovered of the last frame."""
        return self.frame().replace(EL, b"").removesuffix(ED)

    def expect_frame(self, expected):
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            actual = self.frame()
            if actual == expected:
                return
        raise AssertionError(f"expected frame {expected!r}, got {actual!r}")
