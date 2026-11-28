#!/usr/bin/env python3
import os
import re
import subprocess
import sys
import unittest

from test_watch import PYTHON, TESTS


@unittest.skipUnless(sys.platform == "darwin", "macOS backend")
class MacosTests(unittest.TestCase):
    def procargs(self, case):
        result = subprocess.run([str(TESTS / "macos"), case], capture_output=True,
                                text=True, timeout=3)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout

    def run_ptree(self, *args):
        return subprocess.run(["./ptree", *args], capture_output=True, text=True,
                              timeout=3, env={**os.environ, "NO_COLOR": "1"})

    def test_procargs_keep_only_arguments(self):
        """Keep only the arguments of a KERN_PROCARGS2 buffer"""
        self.assertEqual(self.procargs("normal"), "a|b c\n")

    def test_procargs_without_arguments_is_empty(self):
        """Read an empty command line when argc is 0"""
        self.assertEqual(self.procargs("argc-zero"), "\n")

    def test_procargs_stop_at_buffer_end(self):
        """Never read past the end of a KERN_PROCARGS2 buffer"""
        for case, expected in (("short-argc", "a|b"), ("unterminated", "a"),
                               ("no-exec-nul", ""), ("tiny", "")):
            with self.subTest(case=case):
                self.assertEqual(self.procargs(case), expected + "\n")

    @unittest.skipIf(os.geteuid() == 0, "root reads every process")
    def test_other_users_processes_show_dashes(self):
        """Show dashes and the name for another user's process"""
        result = self.run_ptree("-p", "1")
        self.assertEqual(result.returncode, 0, result.stderr)
        cpu_width = len(f"{os.sysconf('SC_NPROCESSORS_ONLN') * 100:.1f}")
        self.assertEqual(result.stdout.splitlines()[1],
                         f"{'1':>5} {'-':>{cpu_width}} {'-':>5} [launchd]")

    @unittest.skipIf(os.geteuid() == 0, "root reads every process")
    def test_filter_never_matches_hidden_command_lines(self):
        """Never match a command line ptree can't read"""
        result = self.run_ptree("-l", "-f", "^/sbin/launchd$")
        self.assertEqual((result.returncode, result.stdout, result.stderr), (1, "", ""))

    def test_pid_zero_is_the_kernel_task(self):
        """Select PID 0, the kernel task, with launchd under it"""
        result = self.run_ptree("-p", "0")
        self.assertEqual(result.returncode, 0, result.stderr)
        rows = result.stdout.splitlines()
        self.assertRegex(rows[1], r"^\s*0 .*kernel_task")
        self.assertRegex(rows[2], r"^\s*1 .*\\_ .*launchd")

    def test_zombie_shows_name_and_dashes(self):
        """Keep a zombie in the tree with its name and dashes"""
        proc = subprocess.Popen([
            PYTHON, "-u", "-c",
            "import os, sys\n"
            "child = os.fork()\n"
            "if child == 0:\n"
            "    os._exit(0)\n"
            "os.waitid(os.P_PID, child, os.WEXITED | os.WNOWAIT)\n"
            "print(child)\n"
            "sys.stdin.readline()\n"
            "os.waitpid(child, 0)\n",
        ], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

        def cleanup():
            proc.stdin.close()
            proc.wait(timeout=2)
            proc.stdout.close()

        self.addCleanup(cleanup)
        zombie = int(proc.stdout.readline())
        result = self.run_ptree("-p", str(zombie))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertRegex(result.stdout.splitlines()[1],
                         rf"^\s*{zombie}\s+-\s+- \[.+\]$")


if __name__ == "__main__":
    unittest.main()
