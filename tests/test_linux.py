#!/usr/bin/env python3
import subprocess
import sys
import unittest

from test_watch import TESTS


@unittest.skipUnless(sys.platform.startswith("linux"), "Linux backend")
class LinuxTests(unittest.TestCase):
    def scan(self, case):
        result = subprocess.run([str(TESTS / "linux"), case], capture_output=True,
                                text=True, timeout=3)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout

    def test_vanished_process_is_skipped(self):
        """Skip a listed PID whose stat is gone and finish the scan"""
        self.assertEqual(self.scan("vanished"), "found self: yes, ended: end\n")

    def test_readdir_error_is_reported(self):
        """Report a failed /proc listing instead of ending the scan"""
        self.assertEqual(self.scan("readdir-error"),
                         "found self: no, ended: Input/output error\n")
