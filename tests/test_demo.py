import http.cookiejar
import json
import os
import secrets
import socket
import subprocess
import sys
import time
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import HTTPCookieProcessor, Request, build_opener

from websockets.sync.client import connect


ROOT = Path(__file__).resolve().parents[1]


def unused_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


class Browser:
    def __init__(self, port):
        self.base = f"http://127.0.0.1:{port}"
        self.cookies = http.cookiejar.CookieJar()
        self.opener = build_opener(HTTPCookieProcessor(self.cookies))

    def send(self, path, body=None, status=200):
        data = json.dumps(body).encode() if body is not None else None
        request = Request(self.base + path, data=data, headers={"Content-Type": "application/json"})
        try:
            response = self.opener.open(request, timeout=5)
        except HTTPError as error:
            response = error
        with response:
            result = json.load(response)
            if response.status != status:
                raise AssertionError(f"{path}: expected {status}, got {response.status}: {result}")
            return result

    def state(self, view="dashboard", role=""):
        return self.send(f"/api/state/{view}?role={role}")

    def login(self):
        self.send("/api/staff/login", {"username": "er", "password": "er-demo"})

    def ws(self, view):
        headers = {"Cookie": "; ".join(f"{cookie.name}={cookie.value}" for cookie in self.cookies)}
        return connect(self.base.replace("http", "ws") + "/ws/" + view,
                       additional_headers=headers, origin=self.base, open_timeout=5)


def await_feed(stream, predicate):
    end = time.monotonic() + 5
    while time.monotonic() < end:
        snapshot = json.loads(stream.recv(timeout=end - time.monotonic()))
        if predicate(snapshot):
            return snapshot
    raise AssertionError("WebSocket did not broadcast the expected state")


class DemoTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.core_port, cls.web_port = unused_port(), unused_port()
        while cls.core_port == cls.web_port:
            cls.web_port = unused_port()
        cls.env = {**os.environ, "ER_CORE_PORT": str(cls.core_port), "ER_CORE_KEY": secrets.token_hex(16),
                   "ER_BIND": "127.0.0.1", "ER_CORE_HOST": "127.0.0.1", "ER_DEMO": "1",
                   "ER_GPIO_CHIP": "", "ER_ACK_TIMEOUT": "3", "ER_COOKIE_SECURE": "0",
                   "ER_STAFF_USER": "er", "ER_STAFF_PASSWORD": "er-demo"}
        cls.start_core()
        server = subprocess.Popen(
            [sys.executable, "-m", "uvicorn", "server.app:app", "--host", "127.0.0.1",
             "--port", str(cls.web_port), "--log-level", "warning"],
            cwd=ROOT, env=cls.env,
        )
        cls.addClassCleanup(cls.stop, server)
        end = time.monotonic() + 6
        while time.monotonic() < end:
            if server.poll() is not None:
                raise RuntimeError(f"Uvicorn exited: {server.returncode}")
            try:
                if Browser(cls.web_port).state()["online"]:
                    return
            except OSError:
                pass
            time.sleep(0.05)
        raise RuntimeError("FastAPI or C core did not become ready")

    @classmethod
    def start_core(cls):
        cls.core_process = subprocess.Popen(
            [os.getenv("ER_TEST_CORE", str(ROOT / "rpi" / "er-core"))], cwd=ROOT, env=cls.env,
            stdout=subprocess.DEVNULL,
        )
        cls.addClassCleanup(cls.stop, cls.core_process)

    @staticmethod
    def stop(process):
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()

    def setUp(self):
        self.staff = self.browser()
        self.staff.login()
        self.load("routine")

    def browser(self):
        return Browser(self.web_port)

    def load(self, scenario):
        self.staff.send("/api/demo/load", {"scenario": scenario})
        self.instance = self.staff.state()["instance"]

    def register(self, symptoms="頭暈、胸悶"):
        patient = self.browser()
        patient.state("patient")
        case = patient.send("/api/patient/register", {"symptoms": symptoms, "location": "A"})
        return patient, case

    def claim(self, code):
        patient = self.browser()
        patient.state("patient")
        case = patient.send(f"/api/demo/claim/{code}", {})
        return patient, case

    def action(self, task, action, role=None, client=None, status=200, **fields):
        return (client or self.staff).send(f"/api/staff/task/{task['id']}", {
            "instance": self.instance, "role": role or task["nurse"], "lease": task["lease"],
            "action": action, **fields,
        }, status)

    def triage(self, case, level=3, bed=False):
        return self.staff.send(f"/api/staff/triage/{case['id']}",
                               {"role": "N01", "level": level, "needs_bed": bed})

    def visit(self, case, action, outcome="leave", doctor="D02"):
        return self.staff.send(f"/api/staff/visit/{case['id']}",
                               {"role": doctor, "action": action, "outcome": outcome})

    def test_registered_patient_help_and_duplicate_staff(self):
        patient, case = self.register()
        self.assertEqual((case["code"], case["status"]), ("P07", "triage"))
        self.assertEqual(patient.state("patient")["patient"]["id"], case["id"])
        self.assertIsNone(self.browser().state("patient")["patient"])
        other_nurse_phone = self.browser()
        other_nurse_phone.login()
        with patient.ws("patient") as patient_feed, self.browser().ws("dashboard") as monitor:
            await_feed(patient_feed, lambda state: (state.get("patient") or {}).get("code") == "P07")
            with ThreadPoolExecutor(max_workers=4) as pool:
                results = list(pool.map(lambda _: patient.send("/api/patient/help", {}), range(4)))
            task = results[0]
            self.assertEqual({t["id"] for t in results}, {task["id"]})
            self.assertEqual((task["nurse"], task["location"], task["status"]), ("N03", "A", "assigned"))
            snapshot = await_feed(monitor, lambda state: bool(state.get("tasks")))
            self.assertNotIn("symptoms", snapshot["patients"][0])
            self.assertNotIn("owner", snapshot["patients"][0])
            self.action(task, "accept", client=self.browser(), status=401)
            self.action(task, "accept", "D02", status=403)
            self.action(task, "arrive", status=409)
            self.action(task, "accept", "N04", status=409)
            self.action(task, "accept")
            replay = self.action(task, "accept", client=other_nurse_phone)
            self.assertEqual(replay["status"], "en_route")
            self.assertEqual(self.staff.state("staff", "N04")["tasks"], [])
            self.assertEqual(other_nurse_phone.state("staff", "N03")["tasks"][0]["id"], task["id"])
            await_feed(patient_feed, lambda state: (state.get("task") or {}).get("status") == "en_route")
            arrived = self.action(task, "arrive")
            self.assertIsInstance(arrived["travel_seconds"], int)
            await_feed(patient_feed, lambda state: (state.get("task") or {}).get("status") == "arrived")
            self.action(task, "complete")
            snapshot = await_feed(patient_feed, lambda state: (state.get("task") or {}).get("status") == "done")
            self.assertEqual(snapshot["patient"]["level"], 0)
            events = self.staff.state()["events"]
            self.assertEqual(sum("已接單並出發" in event["message"] for event in events), 1)

    def test_simulated_site_bell_requires_arrival_before_linking(self):
        patient, waiting = self.claim_after_consult_load()
        task = self.staff.send("/api/demo/bell", {})
        self.assertEqual((task["location"], task["patient"], task["kind"]), ("A", None, "site"))
        self.assertEqual(self.staff.send("/api/demo/bell", {})["id"], task["id"])
        self.action(task, "link", patient=waiting["id"], status=409)
        self.action(task, "accept")
        self.action(task, "arrive")
        self.assertEqual(self.staff.state("staff", "N03")["nearby"][0]["code"], "P06")
        self.action(task, "complete", status=409)
        _, wrong_room = self.claim("P08")
        self.action(task, "link", patient=wrong_room["id"], status=409)
        linked = self.action(task, "link", patient=waiting["id"])
        self.assertEqual(linked["patient"], "P06")
        self.assertEqual(patient.state("patient")["task"]["status"], "arrived")
        self.action(task, "complete", level=4)
        self.assertEqual(patient.state("patient")["patient"]["level"], 4)

    def claim_after_consult_load(self):
        self.load("consult")
        return self.claim("P06")

    def test_called_patient_location_and_complete_visit(self):
        patient, case = self.register()
        time.sleep(1.05)
        called = self.triage(case)
        self.assertEqual((called["status"], called["location"], called["destination"]), ("called", "A", "R2"))
        task = patient.send("/api/patient/help", {})
        self.assertEqual(task["location"], "A")
        self.action(task, "accept")
        self.action(task, "arrive")
        self.action(task, "complete", level=2)
        visiting = self.visit(case, "start")
        self.assertEqual((visiting["location"], visiting["destination"]), ("R2", None))
        self.assertGreaterEqual(visiting["wait_seconds"], 1)
        time.sleep(1.05)
        finished = self.visit(case, "finish")
        self.assertEqual(finished["wait_seconds"], visiting["wait_seconds"])
        self.assertEqual(patient.state("patient")["patient"]["status"], "discharged")
        self.assertTrue(all(not room["patient_id"] for room in self.staff.state()["rooms"]))

    def test_nursing_and_consultation_can_complete_independently(self):
        self.load("consult")
        p08, consult = self.claim("P08")
        p06, waiting = self.claim("P06")
        task = p08.send("/api/patient/help", {})
        other = p06.send("/api/patient/help", {})
        self.assertEqual((task["location"], task["nurse"], other["nurse"]), ("R2", "N03", "N04"))
        self.action(task, "accept")
        self.action(task, "arrive")
        self.action(task, "complete")
        self.assertEqual(p08.state("patient")["patient"]["status"], "consulting")
        self.action(other, "accept")
        self.action(other, "arrive")
        self.visit(consult, "finish")
        self.assertEqual(p06.state("patient")["task"]["id"], other["id"])
        self.assertEqual(p06.state("patient")["task"]["status"], "arrived")
        self.action(other, "complete")

    def test_preemption_busy_queue_and_first_in_first_out(self):
        self.load("preempt")
        patient, _ = self.claim("P07")
        escort = self.staff.state("staff", "N03")["tasks"][0]
        task = patient.send("/api/patient/help", {})
        self.assertEqual(task["nurse"], "N03")
        self.action(escort, "accept", status=409)
        snapshot = self.staff.state()
        self.assertTrue(any("一般帶位" in e["message"] and "退回隊列" in e["message"] for e in snapshot["events"]))
        self.assertEqual(sum(t["kind"] == "escort" and t["status"] == "arrived" for t in snapshot["tasks"]), 4)
        second, _ = self.register()
        third, _ = self.register()
        queued = second.send("/api/patient/help", {})
        self.assertEqual(queued["status"], "queued")
        self.assertEqual(third.send("/api/patient/help", {})["status"], "queued")
        self.action(task, "accept")
        self.action(task, "arrive")
        self.action(task, "complete")
        snapshot = self.staff.state("staff", "N03")
        self.assertEqual(snapshot["tasks"][0]["id"], queued["id"])
        self.assertEqual(third.state("patient")["task"]["status"], "queued")

    def test_ack_timer_rejects_old_assignment(self):
        patient, _ = self.register()
        task = patient.send("/api/patient/help", {})
        with patient.ws("patient") as monitor:
            changed = await_feed(monitor, lambda state: (state.get("task") or {}).get("nurse") == "N04")["task"]
        self.assertEqual(changed["id"], task["id"])
        self.assertNotEqual(changed["lease"], task["lease"])
        self.action(task, "accept", status=409)
        self.action(changed, "accept")
        self.assertTrue(any("接單逾時" in e["message"] for e in self.staff.state()["events"]))

    def test_full_beds_and_next_patient_allocated_on_release(self):
        cases = []
        for index in range(12):
            _, case = self.register()
            self.triage(case, bed=True)
            self.visit(case, "start")
            closed = self.visit(case, "finish", "bed")
            cases.append(closed)
            self.assertEqual(closed["status"], "bed" if index < 10 else "wait_bed")
        self.staff.send(f"/api/staff/bed/{cases[0]['id']}/release", {"role": "N01"})
        snapshot = self.staff.state()
        self.assertEqual(snapshot["beds"][0]["patient_id"], cases[10]["id"])
        self.assertEqual(snapshot["patients"][-1]["status"], "wait_bed")
        self.assertEqual(len({b["patient_id"] for b in snapshot["beds"]}), 10)

    def test_triage_priority_and_original_registration_order(self):
        full = []
        for doctor in ("D02", "D01", "D03"):
            _, case = self.register()
            self.triage(case)
            self.visit(case, "start", doctor=doctor)
            full.append(case)
        _, first = self.register()
        _, second = self.register()
        _, urgent = self.register()
        self.triage(second, 4)
        self.triage(first, 4)
        self.triage(urgent, 1)
        self.visit(full[0], "finish")
        self.assertEqual(self.staff.state("staff", "D02")["room"]["patient_id"], urgent["id"])
        self.visit(full[1], "finish", doctor="D01")
        self.assertEqual(self.staff.state("staff", "D01")["room"]["patient_id"], first["id"])

    def test_link_loss_refuses_to_confirm_and_resynchronizes(self):
        patient, _ = self.register()
        with patient.ws("patient") as monitor:
            await_feed(monitor, lambda state: state.get("online"))
            self.stop(self.core_process)
            await_feed(monitor, lambda state: not state.get("online"))
            patient.send("/api/patient/help", {}, status=503)
            try:
                self.start_core()
                snapshot = await_feed(monitor, lambda state: state.get("online"))
                self.assertNotEqual(snapshot["instance"], self.instance)
                self.assertIsNone(snapshot["patient"])
            finally:
                # Keep the shared test server usable even if the feed assertion fails.
                if self.core_process.poll() is not None:
                    self.start_core()


if __name__ == "__main__":
    unittest.main()
