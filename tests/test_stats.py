#!/usr/bin/env python3
import fcntl
import os
import select
import signal
import subprocess
import sys
import time
import unittest

from test_watch import PTREE, SLEEP, Watch

MARKER = "Buffer memory statistics (bytes):\n"
MODES = ([], ["--stats"])


def full_pipe():
    """Return a pipe already full, so a write to it blocks before sending."""
    read_fd, write_fd = os.pipe()
    os.set_blocking(write_fd, False)
    for size in (65536, 1):
        try:
            while True:
                os.write(write_fd, b"x" * size)
        except BlockingIOError:
            pass
    os.set_blocking(write_fd, True)
    return read_fd, write_fd


def wait_sleeping(pid, timeout=3):
    """Wait for pid to sleep, which the caller arranges to mean a blocked write."""
    deadline = time.monotonic() + timeout
    while True:
        state = subprocess.run(["ps", "-o", "stat=", "-p", str(pid)],
                               capture_output=True, text=True).stdout.strip()
        if state.startswith("S"):
            return
        if time.monotonic() > deadline:
            raise AssertionError(f"pid {pid} never blocked: {state!r}")
        time.sleep(0.01)


class StatsTests(unittest.TestCase):
    def setUp(self):
        self.root = subprocess.Popen(["sleep", "60"])
        self.addCleanup(self.stop_root)

    def stop_root(self):
        self.root.terminate()
        self.root.wait(timeout=2)

    def spawn(self, args, stdout):
        proc = subprocess.Popen([PTREE, *args], stdout=stdout,
                                stderr=subprocess.PIPE)

        def cleanup():
            if proc.poll() is None:
                proc.kill()
            proc.wait(timeout=2)
            proc.stderr.close()

        self.addCleanup(cleanup)
        return proc

    def assert_stop_stderr(self, args, text):
        """A stop leaves only the report, when requested, on stderr"""
        if "--stats" in args:
            self.assertTrue(text.startswith(MARKER), text)
            self.report(text)
        else:
            self.assertEqual(text, "")

    def report(self, text):
        self.assertEqual(text.count(MARKER), 1, text)
        lines = text.split(MARKER)[1].splitlines()
        self.assertEqual(lines[0].split(), [
            "purpose", "allocs", "alloc_bytes", "reallocs", "grow_bytes",
            "frees", "free_bytes", "peak_bytes",
        ])
        rows = {}
        for line in lines[1:]:
            fields = line.split()
            self.assertEqual(len(fields), 8, line)
            name = fields[0]
            self.assertNotIn(name, rows)
            values = list(map(int, fields[1:]))
            rows[name] = dict(zip(lines[0].split()[1:], values))
            row = rows[name]
            self.assertEqual(row["allocs"], row["frees"], line)
            self.assertEqual(row["alloc_bytes"] + row["grow_bytes"],
                             row["free_bytes"], line)
            self.assertGreater(row["peak_bytes"], 0, line)
            self.assertLessEqual(row["peak_bytes"], row["free_bytes"], line)
        self.assertNotIn("untagged", rows)
        self.assertEqual(lines[-1].split()[0], "total")
        total = rows.pop("total")
        for field in ("allocs", "alloc_bytes", "reallocs", "grow_bytes",
                      "frees", "free_bytes"):
            self.assertEqual(total[field], sum(row[field] for row in rows.values()))
        self.assertGreaterEqual(total["peak_bytes"],
                                max(row["peak_bytes"] for row in rows.values()))
        self.assertLessEqual(total["peak_bytes"],
                             sum(row["peak_bytes"] for row in rows.values()))
        return rows

    @staticmethod
    def purposes():
        """Buffer purposes shared by all output modes"""
        names = {"frame", "snapshot.table", "snapshot.keys", "snapshot.queue",
                 "snapshot.stack", "snapshot.commands"}
        if sys.platform == "darwin":
            names.add("backend.procs")
        else:
            names.update({"backend.dirents", "backend.file"})
        return names

    def test_stats_report_on_stderr_after_cleanup(self):
        """Report balanced allocation counts and bytes without changing PID output"""
        args = ["-l", "-p", str(self.root.pid)]
        plain = subprocess.run([PTREE, *args], capture_output=True, text=True,
                               timeout=3)
        self.assertEqual(plain.returncode, 0, plain.stderr)
        self.assertEqual(plain.stderr, "")
        result = subprocess.run([PTREE, "--stats", *args], capture_output=True,
                                text=True, timeout=3)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, plain.stdout)
        rows = self.report(result.stderr)
        self.assertEqual(set(rows), self.purposes())
        for name, row in rows.items():
            self.assertEqual(row["allocs"], 1, name)
        self.assertEqual(rows["frame"]["peak_bytes"], 4096)

    def test_tree_buffers_are_tagged(self):
        """Identify every owning buffer by purpose in a tree run"""
        result = subprocess.run([PTREE, "--stats", "-p", str(self.root.pid)],
                                capture_output=True, text=True, timeout=3)
        self.assertEqual(result.returncode, 0, result.stderr)
        rows = self.report(result.stderr)
        self.assertEqual(set(rows), self.purposes())
        for name, row in rows.items():
            self.assertEqual(row["allocs"], 1, name)

    def test_runtime_error_still_reports_after_cleanup(self):
        """Print balanced statistics even when the requested PID is missing"""
        result = subprocess.run([PTREE, "--stats", "-p", "2147483647"],
                                capture_output=True, text=True, timeout=3)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(result.stdout, "")
        self.assertIn("pid 2147483647 not found", result.stderr)
        rows = self.report(result.stderr)
        self.assertIn("snapshot.table", rows)
        self.assertEqual(rows["frame"]["reallocs"], 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "/dev/full is Linux-only")
    def test_large_stdout_write_failure(self):
        """Report failure when a large frame cannot be written to stdout"""
        # Exceed the 64 KiB stdout buffer so fwrite itself must write.
        root = subprocess.Popen(["ptree-stats-" + "x" * 120000, "60"],
                                executable=SLEEP)
        self.addCleanup(root.wait, timeout=2)
        self.addCleanup(root.terminate)
        for mode in MODES:
            with self.subTest(mode=mode), open("/dev/full", "wb") as sink:
                result = subprocess.run([PTREE, *mode, "-p", str(root.pid)],
                                        stdout=sink, stderr=subprocess.PIPE,
                                        text=True, timeout=3)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertTrue(result.stderr.startswith("stdout: "), result.stderr)
                if "--stats" in mode:
                    self.report(result.stderr)

    def test_watch_signals_report_combined_snapshots(self):
        """Combine both snapshots and report before exiting on SIGINT or SIGTERM"""
        for signum in (signal.SIGINT, signal.SIGTERM):
            with self.subTest(signal=signum):
                watch = Watch(self, ["--stats", "--watch=0.05", "-p",
                                     str(self.root.pid)])
                for _ in range(3):
                    watch.read_until(b"COMMAND\n")
                    watch.read_until(b"\n")
                watch.proc.send_signal(signum)
                self.assertEqual(watch.proc.wait(timeout=2), -signum)
                rows = self.report(watch.proc.stderr.read().decode())
                self.assertEqual(set(rows), self.purposes())
                for name in self.purposes():
                    self.assertEqual(rows[name]["allocs"],
                                     2 if name.startswith("snapshot.") else 1)

    def test_watch_signal_interrupts_long_sleep(self):
        """A shutdown signal wakes a long watch interval promptly"""
        for flag in ("-l", "-c"):
            with self.subTest(format=flag):
                watch = Watch(self, ["--stats", "--watch=60", flag, "-p",
                                     str(self.root.pid)])
                watch.read_until(b"\n")
                watch.proc.send_signal(signal.SIGINT)
                self.assertEqual(watch.proc.wait(timeout=2), -signal.SIGINT)
                rows = self.report(watch.proc.stderr.read().decode())
                for name, row in rows.items():
                    self.assertEqual(row["allocs"], 1, name)

    def test_watch_signal_interrupts_blocked_output(self):
        """Stop and report even when a large frame fills an unread stdout pipe"""
        root = subprocess.Popen(["ptree-stats-" + "x" * 120000, "60"],
                                executable=SLEEP)
        self.addCleanup(root.wait, timeout=2)
        self.addCleanup(root.terminate)
        for mode in MODES:
            for signum in (signal.SIGINT, signal.SIGTERM):
                with self.subTest(mode=mode, signal=signum):
                    read_fd, write_fd = os.pipe()
                    self.addCleanup(os.close, read_fd)
                    try:
                        if hasattr(fcntl, "F_SETPIPE_SZ"):
                            fcntl.fcntl(write_fd, fcntl.F_SETPIPE_SZ, 4096)
                        args = [*mode, "--watch=60", "-p", str(root.pid)]
                        proc = self.spawn(args, write_fd)
                    finally:
                        os.close(write_fd)
                    self.assertTrue(select.select([read_fd], [], [], 3)[0])
                    proc.send_signal(signum)
                    # Keep the reader open without draining it until ptree exits.
                    self.assertEqual(proc.wait(timeout=2), -signum)
                    self.assert_stop_stderr(args, proc.stderr.read().decode())

    def test_signal_before_blocked_write_sends_anything(self):
        """A stop signal while a write waits on a full pipe prints no error"""
        for mode in MODES:
            with self.subTest(mode=mode):
                read_fd, write_fd = full_pipe()
                self.addCleanup(os.close, read_fd)
                try:
                    args = [*mode, "--watch=60", "-l", "-p", str(self.root.pid)]
                    proc = self.spawn(args, write_fd)
                finally:
                    os.close(write_fd)
                wait_sleeping(proc.pid)
                proc.send_signal(signal.SIGINT)
                self.assertEqual(proc.wait(timeout=2), -signal.SIGINT)
                self.assert_stop_stderr(args, proc.stderr.read().decode())

    def test_inherited_ignored_signal_stays_ignored(self):
        """Keep ignoring a stop signal the parent ignored"""
        def ignore_sigint():
            signal.signal(signal.SIGINT, signal.SIG_IGN)

        for mode in MODES:
            with self.subTest(mode=mode):
                args = [*mode, "--watch=0.05", "-l", "-p", str(self.root.pid)]
                watch = Watch(self, args, preexec_fn=ignore_sigint)
                watch.read_until(b"\n")
                watch.proc.send_signal(signal.SIGINT)
                time.sleep(0.3)
                self.assertIsNone(watch.proc.poll())
                watch.proc.send_signal(signal.SIGTERM)
                self.assertEqual(watch.proc.wait(timeout=2), -signal.SIGTERM)
                self.assert_stop_stderr(args, watch.proc.stderr.read().decode())

    def test_closed_reader_stops_by_sigpipe(self):
        """Report and exit by SIGPIPE once the stdout reader goes away"""
        for mode in MODES:
            with self.subTest(mode=mode):
                args = [*mode, "--watch=0.05", "-l", "-p", str(self.root.pid)]
                watch = Watch(self, args)
                watch.read_until(b"\n")
                watch.proc.stdout.close()
                self.assertEqual(watch.proc.wait(timeout=2), -signal.SIGPIPE)
                self.assert_stop_stderr(args, watch.proc.stderr.read().decode())


if __name__ == "__main__":
    unittest.main()
