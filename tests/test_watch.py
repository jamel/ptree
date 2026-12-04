#!/usr/bin/env python3
import fcntl
import os
import signal
import struct
import subprocess
import termios
import time
import unittest
import uuid

from support import (ED, EL, HIDE_CURSOR, PTREE, PYTHON, SHOW_CURSOR, SLEEP,
                     SYNC_BEGIN, SYNC_END, Watch)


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
