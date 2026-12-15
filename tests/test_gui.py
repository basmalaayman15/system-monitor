"""GUI back-end tests: start server.py for real and talk HTTP to it."""
import json
import os
import socket
import subprocess
import sys
import time
import unittest
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SERVER = os.path.join(ROOT, "gui", "server.py")
BIN = os.path.join(ROOT, "build", "sysmon")
FX = os.path.join(ROOT, "tests", "fixtures", "proc_a")


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Server:
    def __init__(self, *extra):
        self.port = free_port()
        self.p = subprocess.Popen([sys.executable, SERVER, "--port", str(self.port), *extra],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.base = f"http://127.0.0.1:{self.port}"
        for _ in range(50):
            try:
                urllib.request.urlopen(self.base + "/api/config", timeout=1)
                return
            except OSError:
                time.sleep(0.1)
        raise RuntimeError("server did not start")

    def get(self, path):
        with urllib.request.urlopen(self.base + path, timeout=5) as r:
            return r.status, r.read()

    def post(self, path, body, raw=False):
        data = body if raw else json.dumps(body).encode()
        req = urllib.request.Request(self.base + path, data=data, method="POST")
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                return r.status, json.loads(r.read())
        except urllib.error.HTTPError as e:
            return e.code, json.loads(e.read())

    def stats(self, wait=6):
        end = time.time() + wait
        while time.time() < end:
            _, body = self.get("/api/stats")
            j = json.loads(body)
            if j["status"] != "starting":
                return j
            time.sleep(0.2)
        raise RuntimeError("no data")

    def close(self):
        self.p.terminate()
        self.p.wait(timeout=5)


class GuiServer(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.s = Server("--proc-root", FX)

    @classmethod
    def tearDownClass(cls):
        cls.s.close()

    def test_serves_dashboard_page(self):
        code, body = self.s.get("/")
        self.assertEqual(code, 200)
        self.assertIn(b"Sysmon Dashboard", body)

    def test_stats_come_from_real_binary(self):
        j = self.s.stats()
        self.assertEqual(j["status"], "ok")
        self.assertEqual(j["data"]["memory"]["total_kb"], 8000000)   # fixture value
        self.assertEqual(j["data"]["tasks"]["total"], 3)

    def test_config_change_restarts_collector(self):
        code, cfg = self.s.post("/api/config", {"interval": 0.5, "top": 1, "sort": "mem"})
        self.assertEqual(code, 200)
        j = self.s.stats()
        self.assertEqual(j["config"]["sort"], "mem")
        self.assertEqual(len(j["data"]["processes"]), 1)
        self.assertEqual(j["data"]["processes"][0]["name"], "memhog")

    def test_invalid_config_rejected(self):
        for bad in ({"interval": 0}, {"interval": "x"}, {"top": -1}, {"top": 9999}, {"sort": "name"}):
            code, j = self.s.post("/api/config", bad)
            self.assertEqual(code, 400, bad)
            self.assertIn("error", j)

    def test_malformed_body_rejected(self):
        code, j = self.s.post("/api/config", b"not json", raw=True)
        self.assertEqual(code, 400)
        code, j = self.s.post("/api/config", b"[1,2]", raw=True)
        self.assertEqual(code, 400)

    def test_unknown_path_404(self):
        with self.assertRaises(urllib.error.HTTPError) as cm:
            self.s.get("/nope")
        self.assertEqual(cm.exception.code, 404)


class GuiMissingBinary(unittest.TestCase):
    def test_reports_error_when_binary_missing(self):
        s = Server("--bin", "/no/such/sysmon")
        try:
            j = s.stats()
            self.assertEqual(j["status"], "error")
            self.assertIn("make", j["error"])
        finally:
            s.close()


if __name__ == "__main__":
    unittest.main()
