#!/usr/bin/env python3
"""GUI back-end for sysmon.

Starts the real C binary (`build/sysmon --json`), keeps its latest sample in
memory and serves it to the browser dashboard over a tiny HTTP API:

    GET  /              dashboard (index.html)
    GET  /api/stats     latest sample + collector status
    GET  /api/config    current interval / top / sort
    POST /api/config    change them (the binary is restarted)

Only the Python standard library is used.
"""
import argparse
import json
import os
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_BIN = os.path.join(os.path.dirname(HERE), "build", "sysmon")
SORTS = ("cpu", "mem", "pid")


def validate_config(data):
    """Return (clean_config, error_message)."""
    try:
        interval = float(data.get("interval", 1))
        top = int(data.get("top", 25))
    except (TypeError, ValueError):
        return None, "interval and top must be numbers"
    sort = data.get("sort", "cpu")
    if not 0.2 <= interval <= 60:
        return None, "interval must be between 0.2 and 60 seconds"
    if not 0 <= top <= 500:
        return None, "top must be between 0 (all) and 500"
    if sort not in SORTS:
        return None, "sort must be one of: " + ", ".join(SORTS)
    return {"interval": interval, "top": top, "sort": sort}, None


class Collector:
    """Runs sysmon in the background and remembers its most recent frame."""

    def __init__(self, binary, proc_root=None):
        self.binary = binary
        self.proc_root = proc_root
        self.config = {"interval": 1.0, "top": 25, "sort": "cpu"}
        self.lock = threading.Lock()
        self.frame = None
        self.frame_time = 0.0
        self.error = None
        self.proc = None
        self.generation = 0

    def start(self):
        with self.lock:
            self._spawn_locked()

    def _spawn_locked(self):
        self._kill_locked()
        self.generation += 1
        self.frame, self.error = None, None
        if not os.path.isfile(self.binary):
            self.error = f"sysmon binary not found at {self.binary} - run 'make' first"
            return
        cmd = [self.binary, "--json", "-i", str(self.config["interval"]),
               "-t", str(self.config["top"]), "-s", self.config["sort"]]
        if self.proc_root:
            cmd += ["--proc-root", self.proc_root]
        try:
            self.proc = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                                         stderr=subprocess.PIPE, text=True)
        except OSError as exc:
            self.error = f"cannot start sysmon: {exc}"
            return
        threading.Thread(target=self._reader, args=(self.proc, self.generation),
                         daemon=True).start()

    def _kill_locked(self):
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        self.proc = None

    def _reader(self, proc, gen):
        for line in proc.stdout:
            try:
                frame = json.loads(line)
            except ValueError:
                continue
            with self.lock:
                if gen != self.generation:
                    return
                self.frame, self.frame_time = frame, time.time()
        proc.wait()
        with self.lock:
            if gen == self.generation:       # exited on its own: report why
                msg = (proc.stderr.read() or "").strip()
                self.error = f"sysmon exited (code {proc.returncode}): {msg}"

    def set_config(self, cfg):
        with self.lock:
            self.config = cfg
            self._spawn_locked()

    def snapshot(self):
        with self.lock:
            if self.error:
                return {"status": "error", "error": self.error, "config": self.config}
            if self.frame is None:
                return {"status": "starting", "config": self.config}
            return {"status": "ok", "age": round(time.time() - self.frame_time, 2),
                    "config": self.config, "data": self.frame}

    def stop(self):
        with self.lock:
            self.generation += 1
            self._kill_locked()


def make_handler(collector):
    class Handler(BaseHTTPRequestHandler):
        server_version = "sysmon-gui/1.0"

        def _send(self, code, body, ctype="application/json"):
            if not isinstance(body, bytes):
                body = json.dumps(body).encode()
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            path = self.path.split("?", 1)[0]
            if path in ("/", "/index.html"):
                with open(os.path.join(HERE, "index.html"), "rb") as f:
                    self._send(200, f.read(), "text/html; charset=utf-8")
            elif path == "/api/stats":
                self._send(200, collector.snapshot())
            elif path == "/api/config":
                self._send(200, collector.config)
            else:
                self._send(404, {"error": "not found"})

        def do_POST(self):
            if self.path != "/api/config":
                return self._send(404, {"error": "not found"})
            try:
                length = int(self.headers.get("Content-Length", "0"))
                if not 0 < length <= 4096:
                    raise ValueError("body must be 1-4096 bytes")
                data = json.loads(self.rfile.read(length))
                if not isinstance(data, dict):
                    raise ValueError("body must be a JSON object")
            except ValueError as exc:
                return self._send(400, {"error": f"malformed request: {exc}"})
            cfg, err = validate_config({**collector.config, **data})
            if err:
                return self._send(400, {"error": err})
            collector.set_config(cfg)
            self._send(200, cfg)

        def log_message(self, fmt, *args):   # keep the terminal quiet
            pass

    return Handler


def main():
    ap = argparse.ArgumentParser(description="Dashboard GUI for sysmon")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--bin", default=DEFAULT_BIN, help="path to the sysmon binary")
    ap.add_argument("--proc-root", help="read from this directory instead of /proc")
    args = ap.parse_args()

    collector = Collector(args.bin, args.proc_root)
    collector.start()
    try:
        server = ThreadingHTTPServer((args.host, args.port), make_handler(collector))
    except OSError as exc:
        collector.stop()
        raise SystemExit(f"cannot listen on {args.host}:{args.port}: {exc}")
    print(f"sysmon dashboard: http://{args.host}:{args.port}/   (Ctrl-C to quit)")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        collector.stop()
        server.server_close()


if __name__ == "__main__":
    main()
