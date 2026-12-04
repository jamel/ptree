# Benchmarks

Run `make bench`, or capture CSV directly:

```sh
python3 bench/run.py > before.csv
python3 bench/run.py --sizes 1000 10000 --samples 11 > after.csv
```

The runner honors `CC`, `CFLAGS`, `LDFLAGS`, and `LDLIBS`, builds in a temporary
directory, warms each case once, and reports median/min/max milliseconds. Use
the same compiler, flags, machine, sizes, and scenario for comparisons. Numbers
from Linux and macOS aren't comparable; the backends differ. Timing is not a
pass/fail test; host load affects it.

- `list`, `tree`, `watch`: select and render a synthetic process tree into a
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

Use `--scenario` to choose the input for `list`, `tree`, and `watch`:

| Scenario | Input |
| --- | --- |
| `balanced` (default) | A binary tree with one matched root |
| `wide` | One matched root with every other process as a direct child |
| `deep` | A chain of parent-child relationships with one matched root |
| `forest` | Independent roots, all matched |
| `overlap` | A balanced binary tree where every process matches |

```sh
python3 bench/run.py --scenario forest --modes tree watch
python3 bench/run.py --scenario overlap --modes list tree
python3 bench/run.py --scenario deep --modes tree --sizes 100 500
```

Deep trees produce quadratically growing indentation in tree and watch output;
use smaller sizes for those runs. The `commands`, `commands-color`, and `redraw`
modes do not benchmark the synthetic tree.

Default sizes are 1000, 5000, and 10000; default samples are 7. Use `--modes`
to select cases. CSV includes the selected scenario and goes to stdout;
build/environment details go to stderr.
