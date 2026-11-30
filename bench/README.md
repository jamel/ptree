# Benchmarks

Run `make bench`, or capture CSV directly:

```sh
python3 bench/run.py > before.csv
python3 bench/run.py --sizes 1000 10000 --samples 11 > after.csv
```

The runner honors `CC`, `CFLAGS`, `LDFLAGS`, and `LDLIBS`, builds in a temporary
directory, warms each case once, and reports median/min/max milliseconds. Use
the same compiler, flags, machine, and sizes for comparisons. Numbers from Linux
and macOS aren't comparable; the backends differ. Timing is not a pass/fail
test; host load affects it.

- `list`, `tree`, `watch`: select and render a balanced synthetic tree into a
  frame buffer and write it to `/dev/null`, including topology preparation.
  Watch also matches a previous snapshot. Setup/allocation of the input
  snapshots is outside the timer. The snapshots hold no command lines, so rows
  exercise the name fallback. Process table collection and command reading
  are excluded; the system values and the uptime are read before the timer
  starts. These are phase timings, not end-to-end process-monitor
  performance.
- `commands`, `commands-color`: read and join the benchmark's actual command
  line N times, including an 8 KiB argument, without/with command-name
  extraction.
- `redraw`: redraw N small styled Unicode frames at 24x80 to `/dev/null`,
  including locale work. There is no terminal emulator cost.

Default sizes are 1000, 5000, and 10000; default samples are 7. Use `--modes`
to select cases. CSV goes to stdout; build/environment details go to stderr.
