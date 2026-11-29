"""Deterministic output contracts for traversal and CPU history."""
import subprocess
import unittest

from test_watch import TESTS


class SnapshotTests(unittest.TestCase):
    binary = str(TESTS / "snapshot")

    def run_snapshot(self, mode):
        result = subprocess.run([self.binary, mode], capture_output=True, timeout=3)
        self.assertEqual(result.returncode, 0, result.stderr.decode())
        self.assertEqual(result.stderr, b"")
        return result.stdout.decode()

    def test_shuffled_overlapping_roots_preserve_list_discovery_order(self):
        """Preserve BFS discovery order with overlapping and self-parent roots"""
        self.assertEqual(self.run_snapshot("list"), "90\n40\n10\n70\n50\n20\n60\n")
        self.assertEqual(self.run_snapshot("comma"), "90,40,10,70,50,20,60\n")

    def test_shuffled_roots_render_sorted_depth_first_branches(self):
        """Sort tree siblings while retaining overlapping, missing, and self parents"""
        self.assertEqual(self.run_snapshot("tree"),
                         "    PID  %CPU   RSS COMMAND\n"
                         "     10  10.0  400K [process]\n"
                         "     20  10.0  400K  \\_ [process]\n"
                         "     40  10.0  400K      \\_ [process]\n"
                         "     50  10.0  400K      |   \\_ [process]\n"
                         "     60  10.0  400K      \\_ [process]\n"
                         "     70  10.0  400K [process]\n"
                         "     90  10.0  400K [process]\n")

    def test_repeated_scan_entries_are_listed_without_looping(self):
        """List a PID the scan reported twice without relinking its children"""
        self.assertEqual(self.run_snapshot("duplicates"), "10\n20\n20\n30\n")

    def test_roots_exclude_unselected_siblings(self):
        """Render selected roots without their unselected parent's other children"""
        self.assertEqual(self.run_snapshot("siblings"),
                         "    PID  %CPU   RSS COMMAND\n"
                         "     20   0.0     0 []\n"
                         "     50   0.0     0  \\_ []\n"
                         "     40   0.0     0 []\n")

    def test_out_of_memory_stops_with_status_one(self):
        """Report an allocation failure by its code and exit with status 1"""
        result = subprocess.run([self.binary, "oom"], capture_output=True, timeout=3)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, b"")
        self.assertEqual(result.stderr, b"collect_procs: Cannot allocate memory\n")

    def test_backend_errors_report_the_returned_code(self):
        """Report a failed backend call by the code it returned, with status 1"""
        for mode, what in (("error-scan-open", "collect_procs"),
                           ("error-scan-next", "collect_procs"),
                           ("error-uptime", "print_trees"),
                           ("error-system", "read_system")):
            with self.subTest(mode=mode):
                result = subprocess.run([self.binary, mode], capture_output=True, timeout=3)
                self.assertEqual((result.returncode, result.stdout, result.stderr),
                                 (1, b"", f"{what}: Permission denied\n".encode()))

    def test_sizes_use_binary_units_with_at_most_five_columns(self):
        """Format byte counts with K, M, G, and T at unit and rounding boundaries"""
        self.assertEqual(self.run_snapshot("sizes").splitlines(), [
            "0", "1023", "1.0K", "9.9K", "10K", "10K", "1023K", "1.0M", "1.0M",
            "1.5G", "10G", "1.0T", "1024T", "16777216T",
        ])

    def test_system_values_are_read_once_per_run(self):
        """Read system values once for all the frames of a run"""
        self.assertEqual(self.run_snapshot("system-once").splitlines()[-1], "system reads: 1")

    def test_hidden_usage_renders_dashes(self):
        """Show uncolored dashes for CPU and RSS that cannot be read"""
        self.assertEqual(self.run_snapshot("usage-hidden"),
                         "    PID  %CPU   RSS COMMAND\n"
                         "     10  10.0  400K [process]\n"
                         "     20     -     -  \\_ [process]\n")
        self.assertIn("\x1b[36m     20\x1b[0m     -     - ",
                      self.run_snapshot("usage-hidden-color"))

    def cpu_values(self, mode):
        return [float(line.split()[1]) for line in self.run_snapshot(mode).splitlines()[1:]]

    def test_cpu_history_preserves_identity_and_monotonic_counter_checks(self):
        """Use matching CPU samples, including previously unselected processes"""
        self.assertEqual(self.cpu_values("cpu"), [100, 10, 10, 11, 10, 50])

    def test_cpu_falls_back_without_usable_previous_interval(self):
        """Use lifetime CPU for first samples, empty history, and zero intervals"""
        for mode in ("cpu-first", "cpu-empty", "cpu-zero-interval"):
            with self.subTest(mode=mode):
                self.assertEqual(self.cpu_values(mode), [10, 10, 10, 11, 10, 10])

    def test_cpu_history_after_empty_frame_keeps_all_discovered_processes(self):
        """Use the prior sample after an empty frame with shuffled discovery"""
        self.assertEqual(self.cpu_values("cpu-after-empty-frame"), [900, 800, 700, 700, 500, 400])

    def test_commands_remain_fresh_after_long_empty_and_unreadable_reads(self):
        """Render fresh commands across long, short, empty, and unavailable reads"""
        lines = self.run_snapshot("commands").splitlines()
        commands = [line.split(maxsplit=3)[3] for line in lines if "COMMAND" not in line]
        expected = ["x" * 5000 + " tail", "short", "[process]", "[process]", "line?break", "before"]
        self.assertEqual(commands, expected + expected[:-1] + ["after"])

    def test_command_filter_does_not_reuse_empty_or_unreadable_contents(self):
        """Do not match stale command contents while filtering a process scan"""
        self.assertEqual(self.run_snapshot("commands-filter"),
                         "    PID  %CPU   RSS COMMAND\n"
                         "     20   2.0  400K short\n")

    def test_command_highlighting_survives_buffer_reuse(self):
        """Preserve command highlighting after buffer growth and empty reads"""
        import re
        colored = self.run_snapshot("commands-color")
        self.assertIn("\x1b[97mshort\x1b[0m", colored)
        self.assertIn("[\x1b[97mprocess\x1b[0m]", colored)
        self.assertEqual(re.sub(r"\x1b\[[0-9;]*m", "", colored), self.run_snapshot("commands"))

    def test_redraw_restores_the_callers_thread_locale(self):
        """Render Unicode and restore a non-global caller locale"""
        self.assertEqual(self.run_snapshot("locale"), "\x1b[H\x1b[Jé界é")
