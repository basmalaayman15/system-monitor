"""Integration tests: run the real sysmon binary against fixture /proc trees."""
import json
import os
import subprocess
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(ROOT, "build", "sysmon")
FX = os.path.join(ROOT, "tests", "fixtures")


def run(*args, timeout=10):
    return subprocess.run([BIN, *args], capture_output=True, text=True, timeout=timeout)


def run_json(root, *extra):
    r = run("--proc-root", os.path.join(FX, root), "--json", "-n", "1", "-i", "0.1", *extra)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout.strip().splitlines()[-1])


class NormalOutput(unittest.TestCase):
    def test_json_fields(self):
        d = run_json("proc_a")
        self.assertEqual(d["cpu"]["ncores"], 2)
        self.assertEqual(d["memory"]["total_kb"], 8000000)
        self.assertAlmostEqual(d["memory"]["used_percent"], 50.0)
        self.assertAlmostEqual(d["swap"]["used_percent"], 25.0)
        self.assertEqual(d["tasks"]["total"], 3)
        self.assertEqual(d["tasks"]["running"], 1)
        self.assertEqual(d["errors"], [])
        self.assertAlmostEqual(d["uptime_sec"], 93784.12, places=1)
        self.assertEqual(d["loadavg"]["one"], 0.5)

    def test_process_name_with_parentheses(self):
        names = [p["name"] for p in run_json("proc_a")["processes"]]
        self.assertIn("my (odd) app", names)

    def test_malformed_and_nonpid_entries_are_skipped(self):
        pids = [p["pid"] for p in run_json("proc_a", "-t", "0")["processes"]]
        self.assertEqual(sorted(pids), [1, 42, 77])

    def test_sort_pid_and_mem(self):
        pids = [p["pid"] for p in run_json("proc_a", "-s", "pid")["processes"]]
        self.assertEqual(pids, [1, 42, 77])
        pids = [p["pid"] for p in run_json("proc_a", "-s", "mem")["processes"]]
        self.assertEqual(pids[0], 77)      # memhog has the biggest RSS

    def test_top_limits_rows(self):
        self.assertEqual(len(run_json("proc_a", "-t", "2")["processes"]), 2)

    def test_text_mode(self):
        r = run("--proc-root", os.path.join(FX, "proc_a"), "-n", "1", "-i", "0.1", "--no-color")
        self.assertEqual(r.returncode, 0)
        for needle in ("CPU", "MEM", "SWAP", "Tasks: 3 total", "my (odd) app", "PID"):
            self.assertIn(needle, r.stdout)
        self.assertNotIn("\033", r.stdout)       # no escapes when piped

    def test_periodic_refresh_emits_n_frames(self):
        r = run("--proc-root", os.path.join(FX, "proc_a"), "--json", "-n", "3", "-i", "0.1")
        frames = [json.loads(l) for l in r.stdout.splitlines()]
        self.assertEqual(len(frames), 3)

    def test_real_proc_smoke(self):
        r = run("--json", "-n", "1", "-i", "0.2")
        self.assertEqual(r.returncode, 0, r.stderr)
        d = json.loads(r.stdout)
        self.assertGreater(d["tasks"]["total"], 0)
        self.assertTrue(any(p["pid"] == 1 for p in d["processes"]) or d["tasks"]["total"] > 0)


class MissingFiles(unittest.TestCase):
    def test_broken_proc_does_not_crash(self):
        d = run_json("proc_broken")
        self.assertIsNone(d["cpu"])
        self.assertIsNone(d["memory"])
        self.assertIsNone(d["loadavg"])
        self.assertIsNone(d["uptime_sec"])
        self.assertEqual(len(d["errors"]), 4)
        self.assertEqual(d["tasks"]["total"], 1)

    def test_broken_proc_text_mode_says_na(self):
        r = run("--proc-root", os.path.join(FX, "proc_broken"), "-n", "1", "-i", "0.1")
        self.assertEqual(r.returncode, 0)
        self.assertIn("N/A", r.stdout)

    def test_missing_proc_root(self):
        r = run("--proc-root", "/no/such/dir", "-n", "1")
        self.assertEqual(r.returncode, 1)
        self.assertIn("cannot access", r.stderr)


class BadArguments(unittest.TestCase):
    def check_rejected(self, *args):
        r = run(*args)
        self.assertEqual(r.returncode, 2, args)
        self.assertTrue(r.stderr.strip(), args)

    def test_invalid_values(self):
        for args in (["-i", "0"], ["-i", "abc"], ["-i", "99999"], ["-n", "-1"],
                     ["-t", "x"], ["-s", "bogus"], ["--nope"], ["extra"]):
            with self.subTest(args=args):
                self.check_rejected(*args)

    def test_help_and_version(self):
        self.assertIn("Usage: sysmon", run("--help").stdout)
        self.assertIn("sysmon", run("--version").stdout)


class Signals(unittest.TestCase):
    def test_sigint_exits_cleanly(self):
        import signal, time
        p = subprocess.Popen([BIN, "--json", "-i", "0.2"], stdout=subprocess.PIPE, text=True)
        p.stdout.readline()
        p.send_signal(signal.SIGINT)
        self.assertEqual(p.wait(timeout=5), 0)
        p.stdout.close()


if __name__ == "__main__":
    unittest.main()
