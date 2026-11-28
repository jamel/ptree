#!/usr/bin/env python3
"""Which part of a command line ptree highlights as the command name."""
import subprocess
import unittest

from test_watch import TESTS

LINUX_NAME_MAX = 15
MACOS_NAME_MAX = 16


class CommandNameTests(unittest.TestCase):
    def pick(self, name_max, comm, args):
        result = subprocess.run(
            [str(TESTS / "command_name"), str(name_max), comm, *args],
            capture_output=True, text=True, timeout=3)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout.removesuffix("\n")

    def check(self, cases, name_max=LINUX_NAME_MAX):
        for comm, args, expected in cases:
            with self.subTest(comm=comm, args=args):
                self.assertEqual(self.pick(name_max, comm, args), expected)

    def test_basename_after_directory_path(self):
        """Highlight the basename of argv[0] that matches the process name"""
        self.check([
            ("sleep", ["sleep", "60"], "[sleep]|60"),
            ("sleep", ["/usr/bin/sleep", "60"], "/usr/bin/[sleep]|60"),
            ("my sleep", ["/path with spaces/my sleep", "60"],
             "/path with spaces/[my sleep]|60"),
            ("sleep", ["./sleep"], "./[sleep]"),
        ])

    def test_interpreter_named_process(self):
        """Highlight the interpreter when the process is named after it"""
        # As after `bash ./script.sh`, or a #! script on macOS.
        self.check([
            ("bash", ["/usr/bin/bash", "./some_other_script.sh"],
             "/usr/bin/[bash]|./some_other_script.sh"),
            ("sh", ["/bin/sh", "/tmp/sh"], "/bin/[sh]|/tmp/sh"),
        ])

    def test_script_named_process(self):
        """Highlight a later argument when the process is named after it"""
        # Linux names a #! script's process after the script, not its interpreter.
        self.check([
            ("worker", ["/bin/sh", "./worker"], "/bin/sh|./[worker]"),
            ("some_other_scri", ["/usr/bin/bash", "./some_other_script.sh"],
             "/usr/bin/bash|./[some_other_script.sh]"),
            ("sleep", ["runner", "sleep", "/bin/sleep"], "runner|[sleep]|/bin/sleep"),
        ])

    def test_truncated_process_name(self):
        """Match a process name cut to the OS limit as a prefix of the basename"""
        binary = "/tests/a-very-long-sleeper-name"
        expected = "runner|60|/tests/[a-very-long-sleeper-name]"
        self.check([("a-very-long-sle", ["runner", "60", binary], expected)],
                   name_max=LINUX_NAME_MAX)
        self.check([("a-very-long-slee", ["runner", "60", binary], expected)],
                   name_max=MACOS_NAME_MAX)

    def test_whole_basename_only(self):
        """Match a basename only in full when the process name is not truncated"""
        self.check([
            ("sleep", ["runner", "sleeper"], "[runner]|sleeper"),
            ("sleep", ["runner", "mysleep"], "[runner]|mysleep"),
            ("sleep", ["runner", "/bin/sleep.sh"], "[runner]|/bin/sleep.sh"),
            ("sleep", ["runner", "sleep/"], "[runner]|sleep/"),
        ])

    def test_unmatched_process_name(self):
        """Fall back to argv[0]'s basename when no argument matches"""
        self.check([
            ("renamed", ["/usr/bin/python3", "server.py"],
             "/usr/bin/[python3]|server.py"),
            ("postgres", ["postgres: checkpointer"], "[postgres: checkpointer]"),
            ("", ["/bin/sleep", "", "60"], "/bin/[sleep]||60"),
        ])

    def test_empty_arguments(self):
        """Highlight nothing for an empty command line or argv[0]"""
        self.check([
            ("sleep", [], "[]"),
            ("sleep", [""], "[]"),
            ("sleep", ["", "60"], "[]|60"),
            ("sleep", ["", "sleep"], "|[sleep]"),
        ])


if __name__ == "__main__":
    unittest.main()
