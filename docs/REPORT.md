---
title: "Project 97 - System Monitor CLI"
subtitle: "Systems Programming - Project Report"
---

**Team members / identifiers / responsibilities:** _(fill in: 8-10 members, e.g. /proc parsing, CPU maths, rendering, CLI options, GUI back-end, GUI front-end, unit tests, integration tests, documentation, presentation)_

**Course:** _(fill in)_

# 1. Project overview

**Problem.** Administrators and students need a quick view of what a Linux machine is doing: how busy the CPU is, how much memory is used, and which processes are responsible.

**Purpose and scope.** `sysmon` is a small task manager for the terminal. It reads the `/proc` pseudo-filesystem, displays CPU, memory, swap, load average, uptime and a process table, refreshes periodically, and handles missing files safely (catalog requirement for project 97). A separate browser dashboard (GUI) invokes the same binary.

**Intended users.** Students, developers and administrators on Linux.

# 2. Requirements and use cases

**Functional requirements**

| ID | Requirement | Status |
|---|---|---|
| F1 | Read CPU, memory, process information from `/proc` | Implemented |
| F2 | Refresh periodically (configurable interval) | Implemented |
| F3 | Survive missing or malformed files | Implemented, tested |
| F4 | Sort processes by CPU, memory or PID; limit rows | Implemented |
| F5 | Per-core CPU, swap, load, uptime, task states | Implemented |
| F6 | Machine-readable output (JSON) | Implemented |
| F7 | GUI that drives the real implementation | Implemented |

**Quality requirements.** Clean compile with `-Wall -Wextra -Wpedantic -Wshadow`; no memory errors (checked with AddressSanitizer/UBSan); clear error messages and exit codes; reproducible tests.

**Assumptions / constraints.** Linux kernel with `/proc`; clock ticks from `/proc/<pid>/stat`; no root needed.

**Out of scope.** Killing processes, per-thread view, network/disk I/O statistics, Windows/macOS.

**Scenarios.** (1) A user runs `sysmon -s mem` to find the process using most memory. (2) An evaluator opens the dashboard and filters processes by name. (3) A script calls `sysmon --json -n 1` to collect one sample.

# 3. Design and architecture

```
 /proc/stat, meminfo, loadavg, uptime, <pid>/stat
              |
        procfs.c  (readers + parsers + CPU maths)
              |
        main.c    (sample -> view -> text | JSON)
         |                 |
   terminal UI      --json lines on stdout
                           |
                  gui/server.py  (spawns sysmon, caches latest frame, HTTP API)
                           |
                  gui/index.html (browser dashboard, polls /api/stats)
```

**Modules.**

- `procfs.c/h`: one reader per file (`procfs_read_cpu`, `_mem`, `_load`, `_uptime`, `_procs`). Each returns 0 or -1 and never aborts. Every reader takes a root directory so tests can use fixtures.
- `main.c`: option parsing (`getopt_long` with validation), the sampling loop, the *view* (derived percentages, sorting, task counts), the text renderer and the JSON renderer.
- `gui/server.py`: `Collector` thread runs the binary and keeps the last JSON frame; `ThreadingHTTPServer` exposes `/api/stats` and `/api/config`.
- `gui/index.html`: dashboard with gauges, history chart, per-core bars, task counts and a sortable, filterable process table.

**Key algorithms.**

- *CPU %* = (delta total - delta idle) / delta total between two samples of `/proc/stat`, where idle = idle + iowait. If counters do not advance or go backwards the result is 0.
- *Process CPU %* = delta(utime + stime) / delta(total CPU ticks) x 100 x ncores, so 100 % is one full core. The previous sample is searched with `bsearch` on a PID-sorted list. A process without a baseline (new, or PID reused with another name) shows 0 %.
- *Memory used* = MemTotal - MemAvailable (falls back to Free + Buffers + Cached on old kernels).
- *`/proc/<pid>/stat` parsing* finds the **last** `)` because the command name may contain spaces and parentheses (tested with `my (odd) app`).

**OS interactions.** Directory scanning with `opendir/readdir`; file reads with `fopen/fread`; `nanosleep` interrupted by `SIGINT/SIGTERM` for clean exit; `SIGPIPE` ignored so a closed pipe (GUI stopping) does not crash the tool; `gethostname`, `sysconf(_SC_PAGESIZE)`.

# 4. Implementation details

- Languages and tools: C11 (gcc), Python 3 standard library for the back-end, plain HTML/CSS/JavaScript with inline SVG for the dashboard (no external libraries, works offline).
- Data formats: `/proc` text files in; JSON (one object per line) out.
- Design decisions: processes that vanish between `readdir` and `open` are skipped silently; each unavailable data source becomes `N/A` in text mode and `null` plus an entry in `errors[]` in JSON; the GUI never parses `/proc` itself, so it demonstrates the real C implementation; process names are inserted with `textContent` in the browser so hostile names cannot inject HTML.
- Trade-offs / limitations: Linux only; polling rather than event-driven; a process started between two refreshes shows 0 % for its first sample.

# 5. GUI design and operation

![Dashboard under load (2 cores, 4 busy loops)](docs/gui-filter.png){width=6in}

- **Header**: connection status (live / paused / disconnected), host, uptime, load average.
- **Gauges**: CPU, memory and swap rings; colour turns amber at 60 % and red at 85 %.
- **History**: last 60 samples of CPU (amber) and memory (blue); per-core bars below.
- **Tasks**: total, running, sleeping, zombie/stopped.
- **Controls**: refresh interval (0.5-5 s), rows (10-All), sort key (also by clicking column headers), name filter, Pause/Resume.
- **Communication**: the page polls `GET /api/stats`; changing a control sends `POST /api/config`, the server validates it (400 on bad input) and restarts the binary with new arguments.
- **Errors**: missing binary or crashed process -> red banner with the reason; missing `/proc` data -> "N/A" cards and a note.

![Full dashboard](docs/gui-dashboard.png){width=6in}

Terminal output (`sysmon -i 1 -n 2 -t 8 -c`):

```
      6 I    1    0.0    0.0    0.0 KiB  kworker/R-kvfree_rcu_reclaim
sysmon 1.0.0 - vm - up 00:05:21 - load 1.52 0.43 0.14
CPU  [##############################] 100.0%  (2 cores)
 c0  [##############################] 100.0%
 c1  [##############################] 100.0%
MEM  [##............................]   6.4%  511.4 MiB / 7.8 GiB
Tasks: 70 total, 3 running, 67 sleeping, 0 stopped, 0 zombie

    PID S  THR   CPU%   MEM%        RSS  NAME
    473 R    1   99.0    0.0    1.8 MiB  sh
    474 R    1   99.0    0.0    1.8 MiB  sh
      1 S   15    1.0    0.1    5.8 MiB  process_api
    112 S    7    1.0    3.6  290.0 MiB  claude
      2 S    1    0.0    0.0    0.0 KiB  kthreadd
      3 S    1    0.0    0.0    0.0 KiB  pool_workqueue_release
      4 I    1    0.0    0.0    0.0 KiB  kworker/R-rcu_gp
      5 I    1    0.0    0.0    0.0 KiB  kworker/R-sync_wq
```

# 6. Testing and results

**Environment.** Ubuntu 24.04, gcc 13.3, Python 3, 2 vCPUs.

**Approach.** Deterministic fixtures (`tests/fixtures`) with two consecutive samples (`proc_a`, `proc_b`) and a broken tree (`proc_broken`) are fed to the real binary through `--proc-root`.

| Layer | What is covered | Result |
|---|---|---|
| C unit tests (45 checks) | CPU % (60 % expected from fixtures), per-core, process CPU (32 % expected), counter reset/no-time-elapsed, meminfo, loadavg, uptime, name with parentheses, truncated/garbage stat lines, over-long names, missing files | 45/45 pass |
| CLI integration (14 tests) | JSON fields, text mode, sorting, row limit, periodic frames, malformed and non-PID entries skipped, broken `/proc` -> `null`/`N/A` without crash, missing root -> exit 1, invalid arguments -> exit 2, `--help`, SIGINT clean exit, smoke test on the real `/proc` | all pass |
| GUI server (7 tests) | page served, data from the real binary, config change restarts collector, invalid config -> 400, malformed body -> 400, unknown path -> 404, missing binary -> error status | all pass |
| Sanitizers | ASan + UBSan on fixtures, broken tree and the real `/proc` | no findings |
| Manual | CPU load of 2 busy loops shows about 96 % per core in CLI; dashboard filter/sort/pause checked in headless Chromium, no console errors | as expected |

Actual output of `make test`:

```
./build/test_procfs
cpu parsing and usage
meminfo
loadavg and uptime
process list
pid stat parser edge cases
missing / malformed files

45 checks, 0 failed
python3 -m unittest discover -s tests -v
test_help_and_version (test_cli.BadArguments.test_help_and_version) ... ok
test_invalid_values (test_cli.BadArguments.test_invalid_values) ... ok
test_broken_proc_does_not_crash (test_cli.MissingFiles.test_broken_proc_does_not_crash) ... ok
test_broken_proc_text_mode_says_na (test_cli.MissingFiles.test_broken_proc_text_mode_says_na) ... ok
test_missing_proc_root (test_cli.MissingFiles.test_missing_proc_root) ... ok
test_json_fields (test_cli.NormalOutput.test_json_fields) ... ok
test_malformed_and_nonpid_entries_are_skipped (test_cli.NormalOutput.test_malformed_and_nonpid_entries_are_skipped) ... ok
test_periodic_refresh_emits_n_frames (test_cli.NormalOutput.test_periodic_refresh_emits_n_frames) ... ok
test_process_name_with_parentheses (test_cli.NormalOutput.test_process_name_with_parentheses) ... ok
test_real_proc_smoke (test_cli.NormalOutput.test_real_proc_smoke) ... ok
test_sort_pid_and_mem (test_cli.NormalOutput.test_sort_pid_and_mem) ... ok
test_text_mode (test_cli.NormalOutput.test_text_mode) ... ok
test_top_limits_rows (test_cli.NormalOutput.test_top_limits_rows) ... ok
test_sigint_exits_cleanly (test_cli.Signals.test_sigint_exits_cleanly) ... ok
test_reports_error_when_binary_missing (test_gui.GuiMissingBinary.test_reports_error_when_binary_missing) ... ok
test_config_change_restarts_collector (test_gui.GuiServer.test_config_change_restarts_collector) ... ok
test_invalid_config_rejected (test_gui.GuiServer.test_invalid_config_rejected) ... ok
test_malformed_body_rejected (test_gui.GuiServer.test_malformed_body_rejected) ... ok
test_serves_dashboard_page (test_gui.GuiServer.test_serves_dashboard_page) ... ok
test_stats_come_from_real_binary (test_gui.GuiServer.test_stats_come_from_real_binary) ... ok
test_unknown_path_404 (test_gui.GuiServer.test_unknown_path_404) ... ok

----------------------------------------------------------------------
Ran 21 tests in 2.715s

OK
```

**Defects found and resolved.** A format-truncation compiler warning in the directory scan (buffer enlarged); a redundant clear-screen condition (simplified). **Remaining issues:** none known beyond the limitations listed.

# 7. Build and run instructions

```
make            # build
make test       # unit + integration tests
make run        # terminal monitor
make gui        # dashboard at http://127.0.0.1:8080/
```

Prerequisites: Linux, gcc, make, Python 3. Full option list in `README.md`.

# 8. Conclusion and future work

The project delivers a robust terminal system monitor plus a GUI that exercises the same code. Lessons learned: `/proc` text is untrusted input (names with parentheses, processes that vanish mid-scan); two-sample deltas are needed for any percentage.

Future work: per-thread view, disk and network I/O from `/proc/diskstats` and `/proc/net/dev`, process filtering and kill from the GUI, history export to CSV, cgroup-aware limits.

# 9. References

- `proc(5)` Linux manual page (`man 5 proc`)
- `getopt_long(3)`, `nanosleep(2)`, `sigaction(2)` manual pages
- Project catalog, item 97 "System Monitor CLI"
