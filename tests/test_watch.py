#!/usr/bin/env python3
import fcntl
import os
import pty
import select
import signal
import struct
import subprocess
import sys
import sysconfig
import termios
import time
import unittest
import uuid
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


class WatchTests(unittest.TestCase):
    def process(self, args, **kwargs):
        proc = subprocess.Popen(args, **kwargs)

        def cleanup():
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=2)
            for stream in (proc.stdin, proc.stdout, proc.stderr):
                if stream:
                    stream.close()

        self.addCleanup(cleanup)
        return proc

    def test_default_interval_and_ctrl_c(self):
        """Refresh at the default interval and exit on Ctrl+C"""
        root = self.process(["sleep", "60"])
        watch = Watch(self, ["--watch", "-l", "-p", str(root.pid)])
        self.assertEqual(watch.read_until(b"\n", timeout=1), f"{root.pid}\n".encode())
        start = time.monotonic()
        self.assertEqual(watch.read_until(b"\n", timeout=7), f"{root.pid}\n".encode())
        self.assertGreaterEqual(time.monotonic() - start, 4.5)
        watch.proc.send_signal(signal.SIGINT)
        self.assertEqual(watch.proc.wait(timeout=1), -signal.SIGINT)

    def test_explicit_intervals_and_plain_redirected_output(self):
        """Use custom refresh intervals with plain redirected output"""
        root = self.process(["sleep", "60"])
        for args in (["--watch", "0.05"], ["--watch=0.05"]):
            with self.subTest(args=args):
                watch = Watch(self, [*args, "-c", "-p", str(root.pid)])
                for _ in range(2):
                    self.assertEqual(watch.read_until(b"\n"), f"{root.pid}\n".encode())

    def test_terminal_hides_cursor_until_stopped(self):
        """Hide the cursor while watching and restore it on shutdown"""
        root = self.process(["sleep", "60"])
        for flags in ([], ["-l"], ["-c"]):
            for signum in (signal.SIGINT, signal.SIGTERM, signal.SIGPIPE):
                with self.subTest(flags=flags, signal=signum):
                    watch = Watch(self, ["--watch=0.05", *flags, "-p",
                                         str(root.pid)], terminal=True)
                    first = watch.read_until(SYNC_END)
                    self.assertIn(HIDE_CURSOR, first[:first.index(SYNC_BEGIN)])
                    self.assertNotIn(SHOW_CURSOR, first)
                    self.assertNotIn(SHOW_CURSOR, watch.read_until(SYNC_END))
                    watch.proc.send_signal(signum)
                    self.assertEqual(watch.proc.wait(timeout=2), -signum)
                    self.assertTrue(watch.read_to_end().endswith(SHOW_CURSOR + SYNC_END))
                    self.assertEqual(watch.proc.stderr.read(), b"")

    def test_terminal_refreshes_children_and_clears_shorter_frames(self):
        """Update child PIDs and erase stale terminal rows"""
        root = self.process([
            PYTHON, "-u", "-c",
            "import subprocess, sys\n"
            "sys.stdin.readline()\n"
            "child = subprocess.Popen(['sleep', '60'])\n"
            "print(child.pid)\n"
            "sys.stdin.readline()\n"
            "child.terminate(); child.wait()\n"
            "print('stopped')\n"
            "sys.stdin.readline()\n",
        ], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        watch = Watch(self, ["--watch=0.05", "-l", "-p", str(root.pid)], terminal=True)
        root_row = f"{root.pid}".encode() + EL + b"\r\n"
        watch.expect_frame(root_row + ED)
        root.stdin.write("start\n")
        root.stdin.flush()
        child_pid = int(root.stdout.readline())
        child_active = True

        def cleanup_child():
            if child_active:
                self.stop_child(child_pid)

        self.addCleanup(cleanup_child)
        watch.expect_frame(root_row + f"{child_pid}".encode() + EL + b"\r\n" + ED)
        root.stdin.write("stop\n")
        root.stdin.flush()
        self.assertEqual(root.stdout.readline(), "stopped\n")
        child_active = False
        watch.expect_frame(root_row + ED)
        root.terminate()
        root.wait(timeout=2)
        watch.expect_frame(ED)
        self.assertIsNone(watch.proc.poll())

    @staticmethod
    def stop_child(pid):
        try:
            os.kill(pid, signal.SIGTERM)
        except ProcessLookupError:
            pass

    def test_filter_keeps_watching_when_matches_appear_and_disappear(self):
        """Keep watching as filter matches come and go"""
        token = "ptree-watch-" + uuid.uuid4().hex
        watch = Watch(self, ["--watch=0.05", "--list", "-f", f"^{token} 60$"], terminal=True)
        watch.expect_frame(ED)
        root = self.process([token, "60"], executable=SLEEP)
        watch.expect_frame(f"{root.pid}".encode() + EL + b"\r\n" + ED)
        root.terminate()
        root.wait(timeout=2)
        watch.expect_frame(ED)
        self.assertIsNone(watch.proc.poll())

    def test_terminal_wraps_and_clips_to_screen_size(self):
        """Wrap and clip output to fit the terminal"""
        root = self.process(["sleep", "60"])
        watch = Watch(self, ["--watch=0.05", "-c", "-p", str(root.pid)],
                      terminal=True, rows=2, cols=1)
        watch.expect_frame("\r\n".join(str(root.pid)[:2]).encode())
        fcntl.ioctl(watch.fd, termios.TIOCSWINSZ, struct.pack("HHHH", 3, 1, 0, 0))
        watch.expect_frame("\r\n".join(str(root.pid)[:3]).encode())

    def test_invalid_intervals(self):
        """Reject invalid refresh intervals"""
        for value in ("", "0", "-1", "abc", "1s", "nan", "inf", "1e100", "1e-100"):
            with self.subTest(interval=value):
                result = subprocess.run([PTREE, f"--watch={value}", "-p", "1"],
                                        capture_output=True, timeout=2)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, b"")
                self.assertIn(b"invalid watch interval", result.stderr)


if __name__ == "__main__":
    unittest.main()
