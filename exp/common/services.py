"""Start an isolated Core and FastAPI pair for local experiments and verification."""

import contextlib
import http.cookiejar
import json
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import time
from urllib.request import HTTPCookieProcessor, Request, build_opener

ROOT = Path(__file__).resolve().parents[2]


def unused_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


class Client:
    def __init__(self, web_port, core_port, key):
        self.url = f"http://127.0.0.1:{web_port}"
        self.core_port = core_port
        self.key = key
        self.opener = build_opener(HTTPCookieProcessor(http.cookiejar.CookieJar()))

    def http(self, path, body=None):
        data = json.dumps(body).encode() if body is not None else None
        with self.opener.open(Request(self.url + path, data, {"Content-Type": "application/json"}),
                              timeout=5) as response:
            return json.load(response)

    def core(self, *parts):
        with socket.create_connection(("127.0.0.1", self.core_port), timeout=5) as sock:
            sock.sendall(("\t".join(map(str, (self.key, *parts))) + "\n").encode())
            with sock.makefile("rb") as stream:
                result = json.load(stream)
        if "error" in result:
            raise RuntimeError(f"{parts}: Core returned {result['error']}")
        return result


@contextlib.contextmanager
def services(log, *, root=ROOT, strategy="original", experiment=False, timing="fixed", role_aware=False, led_mode="off"):
    core_port, web_port = unused_port(), unused_port()
    while core_port == web_port:
        web_port = unused_port()
    key = secrets.token_hex(24)
    env = {**os.environ, "ER_CORE_PORT": str(core_port), "ER_CORE_KEY": key,
           "ER_CORE_HOST": "127.0.0.1", "ER_BIND": "127.0.0.1", "ER_DEMO": "1",
           "ER_GPIO_CHIP": "", "ER_ACK_TIMEOUT": "30", "ER_DEMO_WALK_SECONDS": "5" if experiment else "6",
           "ER_STAFF_USER": "er", "ER_STAFF_PASSWORD": "er-demo", "ER_COOKIE_SECURE": "0",
           "ER_NURSE_STRATEGY": strategy, "ER_EXPERIMENT": str(int(experiment)),
           "ER_ROUTINE_TIMING": timing, "ER_ROLE_AWARE": str(int(role_aware)), "ER_LED_MODE": led_mode}
    with contextlib.ExitStack() as stack:
        for command in ([str(root / "rpi" / "er-core")],
                        [sys.executable, "-m", "uvicorn", "server.app:app", "--host", "127.0.0.1",
                         "--port", str(web_port), "--log-level", "warning"]):
            process = subprocess.Popen(command, cwd=root, env=env, stdout=log, stderr=subprocess.STDOUT)
            stack.callback(stop, process)
        client = Client(web_port, core_port, key)
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise RuntimeError(f"FastAPI exited with {process.returncode}")
            try:
                if client.http("/api/state/dashboard")["online"]:
                    client.http("/api/staff/login", {"username": "er", "password": "er-demo"})
                    break
            except OSError:
                pass
            time.sleep(.05)
        else:
            raise RuntimeError("Core and FastAPI did not become ready")
        yield client
