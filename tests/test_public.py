"""Exercise only our patient gateway on loopback, including signed cookies and WS."""
from concurrent.futures import ThreadPoolExecutor
from http.client import HTTPConnection
import json
import os
from pathlib import Path
from urllib.parse import quote
from urllib.request import urlopen
import socket
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

from websockets.sync.client import connect
from websockets.exceptions import InvalidStatus

from test_demo import unused_port, await_feed
from test_presentation import services, dashboard

HOST = "patient-test.trycloudflare.com"


class GatewayTest(unittest.TestCase):
    def test_isolation_and_same_hospital(self):
        with tempfile.TemporaryFile() as log, tempfile.TemporaryDirectory() as runtime, \
                patch.dict(os.environ, XDG_RUNTIME_DIR=runtime), services(log) as client:
            port = unused_port()
            env = dict(os.environ, ER_CORE_KEY=client.key, ER_CORE_PORT=str(client.core_port),
                       ER_CORE_HOST="127.0.0.1", ER_DEMO="1")
            gateway = subprocess.Popen([sys.executable, "-m", "uvicorn", "server.public:app",
                                        "--no-proxy-headers", "--host", "127.0.0.1", "--port", str(port)],
                                       env=env, stdout=log, stderr=subprocess.STDOUT)
            try:
                epoch = dashboard(client)["instance"]

                def call(path, data=None, cookie="", origin="https://" + HOST, status=200):
                    c = HTTPConnection("127.0.0.1", port, timeout=8)
                    try:
                        c.request("GET" if data is None else "POST", path, None if data is None else json.dumps(data),
                                  {"Host": HOST, "Origin": origin, "Cookie": cookie, "X-ER-Instance": epoch,
                                   "Content-Type": "application/json"})
                        response = c.getresponse()
                        body = response.read()
                        self.assertEqual(status, response.status, (path, body[:100]))
                        return body, response.getheader("set-cookie", "")
                    finally:
                        c.close()

                for _ in range(120):
                    try:
                        if json.loads(call("/api/state/patient")[0])["online"]:
                            break
                    except OSError:
                        pass
                    time.sleep(.1)
                else:
                    self.fail("gateway unavailable")
                from server.app import patient_qr
                status_file = Path(runtime) / "er-command" / "public-url"
                status_file.parent.mkdir()
                with urlopen(client.url + "/api/demo/patient-qr.svg") as response:
                    self.assertEqual(response.read(), patient_qr(client.url + "/patient"))
                for token in ("first", "replacement"):
                    url = f"https://{token}.trycloudflare.com/patient"
                    status_file.write_text(url)
                    self.assertEqual(client.http("/api/demo/public-url")["url"], url)
                    with urlopen(client.url + "/api/demo/public-qr.svg?url=" + quote(url)) as response:
                        self.assertEqual(response.read(), patient_qr(url))
                os.utime(status_file, (1, 1))
                self.assertIsNone(client.http("/api/demo/public-url")["url"])
                for path in ("/staff", "/dashboard", "/dashboard?developer=1", "/api/state/staff",
                             "/api/state/dashboard", "/assets/dashboard.js", "/assets/staff.js", "/docs",
                             "/openapi.json", "/api/demo/patient-url"):
                    call(path, status=404)
                for path in ("/api/demo/presentation", "/api/demo/controller", "/api/demo/load",
                             "/api/staff/login", "/api/demo/claim/P07", "/api/staff/control"):
                    call(path, {}, status=404)
                call("/api/patient/help", {}, status=403)
                cookies = []
                for _ in range(8):
                    body, header = call("/api/state/patient")
                    self.assertFalse(json.loads(body)["demo"])
                    self.assertIn("secure", header.lower())
                    self.assertIn("httponly", header.lower())
                    cookies.append(header.split(";")[0])
                call("/api/patient/help", {}, cookies[0], origin="https://example.org", status=403)
                call("/api/patient/register", dict(location="A", symptoms="test", display_id="<img>"),
                     cookies[0], status=422)
                with ThreadPoolExecutor(8) as pool:
                    patients = list(pool.map(lambda cookie: json.loads(call("/api/patient/register",
                        dict(location="A", symptoms="ignored", display_id="星星"), cookie)[0]), cookies))
                    self.assertEqual(len(set(p["id"] for p in patients)), 8)
                    self.assertFalse(any("owner" in p or p["symptoms"] == "ignored" for p in patients))
                    aids = list(pool.map(lambda cookie: json.loads(call("/api/patient/help",
                        {"patient_id": patients[-1]["id"]}, cookie)[0]), cookies))
                self.assertEqual([a["patient_id"] for a in aids], [p["id"] for p in patients])
                self.assertEqual(dashboard(client)["attendance"]["phone_registered"], 8)

                def wire(path, cookie):
                    return connect("ws://" + HOST + path, sock=socket.create_connection(("127.0.0.1", port)), proxy=None,
                                   additional_headers={"Cookie": cookie}, origin="https://" + HOST)

                for path, cookie in (("/ws/patient", ""), ("/ws/dashboard", cookies[0]), ("/ws/staff", cookies[0])):
                    with self.assertRaises(InvalidStatus):
                        wire(path, cookie)
                with wire("/ws/patient", cookies[0]) as ws:
                    own = await_feed(ws, lambda s: s.get("task") is not None)
                    self.assertEqual([p["id"] for p in own["map"]["patients"]], [patients[0]["id"]])
                    self.assertNotIn("owner", own["patient"])
                for _ in range(7):
                    call("/api/patient/help", {}, cookies[0])
                call("/api/patient/help", {}, cookies[0], status=429)
            finally:
                gateway.terminate()
                gateway.wait(timeout=10)
            self.assertTrue(dashboard(client)["online"])
            self.assertIsNone(client.http("/api/demo/public-url")["url"])
