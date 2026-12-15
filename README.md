# sysmon - System Monitor CLI (Project 97)

A tiny task manager for the terminal. `sysmon` is written in C, reads `/proc` and shows CPU, memory, swap, load and per-process information, refreshing periodically. It tolerates missing or malformed `/proc` files. A browser dashboard (GUI) drives the same binary.

## Prerequisites

Linux, `gcc` (or any C11 compiler), `make`, Python 3.8+ (GUI and tests only; standard library only).

## Build

```bash
make            # builds build/sysmon
```

## Run the CLI

```bash
./build/sysmon                      # refresh every second, top 15 by CPU
./build/sysmon -i 2 -t 30 -s mem -c # 2s refresh, 30 rows, sort by memory, per-core bars
./build/sysmon --json -n 1          # one JSON sample (used by the GUI)
```

### Command-line Options

| Option | Meaning |
|---|---|
| `-i, --interval SEC` | refresh interval, 0.1-3600 (default 1) |
| `-n, --count N` | stop after N refreshes (default: until Ctrl-C) |
| `-t, --top N` | rows to show, 0 = all (default 15) |
| `-s, --sort KEY` | `cpu`, `mem` or `pid` |
| `-c, --cores` | per-core CPU bars |
| `--json` | one JSON object per refresh |
| `--no-clear`, `--no-color` | plain output |
| `--proc-root DIR` | read from DIR instead of `/proc` (testing) |

**Exit codes:**
- `0`: Successful execution.
- `1`: Runtime error (e.g. unreadable proc root).
- `2`: Invalid command-line arguments.

**Process CPU:** 100% = one fully busy core (like `top`).

## Run the GUI

```bash
make gui          # then open http://127.0.0.1:8080/
python3 gui/server.py --port 9000
```

The server starts `build/sysmon --json`, caches the latest sample and serves the dashboard.

### GUI Features

- Refresh interval control.
- Number of displayed processes.
- Process sorting by selected key.
- Process name filter.
- Pause and resume monitoring.

If the binary is missing, the page shows an error banner.

## Tests

Run all tests using:

```bash
make test
```

The test suite includes:
- C unit tests for `/proc` parsing and system information.
- C unit tests for statistical anomaly detection.
- Python integration tests for the CLI and GUI server.

Tests use fixture trees in `tests/fixtures/` (`proc_a`, `proc_b` = two samples, `proc_broken` = missing/garbage files), so results are reproducible.

## Anomaly Detection

Sysmon includes a statistical anomaly detection module implemented in C.

It monitors CPU and memory usage using a rolling window of up to 30 previous samples.

### Features

- Requires at least 10 previous samples before detection.
- Maintains a rolling window of up to 30 samples.
- Calculates the mean and population standard deviation.
- Calculates the Z-score of each new sample.
- Flags values whose absolute Z-score exceeds 3.
- Handles zero-variance cases separately.
- Rejects invalid non-finite input values.
- Performs anomaly detection independently for CPU and memory usage.

### Anomaly Detection Algorithm

The module uses the Z-score statistical method to identify unusual CPU and memory usage patterns.

**Z-score formula:**

\[
Z = \frac{x-\mu}{\sigma}
\]

Where:

- `x`: Current CPU or memory usage.
- `μ`: Mean (average) of previous samples.
- `σ`: Population standard deviation of previous samples.

**Detection threshold:**

- `|Z| > 3`: Anomaly detected.
- `|Z| <= 3`: Normal observation.

The module uses a separate zero-variance check when the standard deviation is approximately zero.

### Implementation Files

- `src/anomaly.c`: Statistical anomaly detection implementation.
- `src/anomaly.h`: Anomaly detection structures and declarations.
- `tests/test_anomaly.c`: Unit tests for anomaly detection.

The anomaly detection results are included in the CLI and JSON monitoring output for integration with the GUI.


## Known Limitations

- **Linux only:** The application reads system information from the Linux `/proc` filesystem.
- **Per-process CPU:** Based on `/proc/<pid>/stat` ticks; a process that starts between two refreshes shows 0% until the next one.
- **Process names:** Names come from `comm` (max 15 chars, truncated to 63 by the tool).
- **Threads:** Threads are not listed individually; the `THR` column is the thread count.
- **GUI security:** The GUI binds to `127.0.0.1` by default and has no authentication.

## Technologies Used

- C (C11): Core system monitoring application.
- Linux `/proc`: Source of system and process information.
- GCC: C compiler.
- Make: Build automation.
- Python 3.8+: GUI HTTP server and integration tests.
- HTML, CSS and JavaScript: Browser dashboard.

## Project Goals

- Monitor CPU and memory usage.
- Display swap and system load information.
- Monitor individual processes.
- Provide configurable refresh intervals and sorting.
- Handle missing or malformed system files safely.
- Detect unusual CPU and memory usage using statistical analysis.
- Provide a browser-based dashboard for monitoring.

