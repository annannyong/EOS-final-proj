import http.cookiejar
import json
import math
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
            expected = status if isinstance(status, tuple) else (status,)
            if response.status not in expected:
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
                   "ER_DEMO_WALK_SECONDS": os.getenv("ER_TEST_WALK_SECONDS", "1"),
                   "ER_STAFF_USER": "er", "ER_STAFF_PASSWORD": "er-demo"}
        cls.start_core()
        server = subprocess.Popen(
            [sys.executable, "-m", "uvicorn", "server.app:app", "--host", "127.0.0.1",
             "--port", str(cls.web_port), "--log-level", "warning"],
            cwd=ROOT, env=cls.env,
        )
        cls.addClassCleanup(cls.stop, server)
        end = time.monotonic() + 15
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
        guards = {"pickup": ("en_route", "pickup_ready"), "deliver": ("picked_up", "delivery_ready"),
                  "arrive": ("en_route", "arrival_ready")}
        if status == 200 and action in guards:
            phase, ready = guards[action]
            self.wait_for_dashboard(lambda s: all(t.get(ready) for t in s["tasks"]
                                    if t["id"] == task["id"] and t["status"] == phase))
        return (client or self.staff).send(f"/api/staff/task/{task['id']}", {
            "instance": self.instance, "role": role or task["nurse"], "lease": task["lease"],
            "action": action, **fields,
        }, status)

    def start_triage(self, case, role="N01", client=None, status=200, wait=True):
        task = (client or self.staff).send(f"/api/staff/triage/{case['id']}/start",
                                          {"role": role, "instance": self.instance}, status)
        if status == 200 and wait and task["status"] == "en_route":
            snapshot = self.wait_for_dashboard(lambda s: any(
                t["id"] == task["id"] and t["status"] == "arrived" for t in s["tasks"]))
            return next(t for t in snapshot["tasks"] if t["id"] == task["id"])
        return task

    def triage(self, case, level=3, bed=False):
        role = next(n["id"] for n in self.staff.state()["staff"] if n["kind"] == "nurse" and n["status"] == "available")
        task = self.start_triage(case, role)
        self.action(task, "complete", level=level, needs_bed=bed)
        return self.case_state(case)

    def case_state(self, case):
        return next(p for p in self.staff.state()["patients"] if p["id"] == case["id"])

    def prepare_bed(self, doctor="D02"):
        phone, case = self.register()
        nurse = next(n["id"] for n in self.staff.state()["staff"] if n["kind"] == "nurse" and n["status"] == "available")
        task = self.start_triage(case, nurse)
        self.action(task, "complete", level=3, needs_bed=True)
        self.visit(case, "start", doctor=doctor)
        self.visit(case, "finish", "bed", doctor=doctor)
        return phone, case

    def assigned_transport(self, case):
        def assigned(state):
            return any(t["patient_id"] == case["id"] and t["kind"] == "transport" and
                       t["status"] == "assigned" for t in state["tasks"])
        state = self.wait_for_dashboard(assigned)
        return next(t for t in state["tasks"] if t["patient_id"] == case["id"] and t["kind"] == "transport" and t["status"] == "assigned")

    def visit(self, case, action, outcome="leave", doctor="D02", status=200, surgery_urgency=2):
        return self.staff.send(f"/api/staff/visit/{case['id']}",
                               {"role": doctor, "action": action, "outcome": outcome, "surgery_urgency": surgery_urgency}, status)

    def resources(self, status=200, **options):
        return self.staff.send("/api/demo/resources", {
            "nurses": 9, "doctors": 3, "er": 2, "triage": 2, "beds": 10, "trolleys": 10, **options,
        }, status)

    def active_task(self, case, kind, location=None):
        return next(t for t in self.staff.state()["tasks"] if t["patient_id"] == case["id"] and
                    t["kind"] == kind and (location is None or t["location"] == location))

    def transfer(self, case, destination, moving):
        task = self.assigned_transport(case)
        self.assertEqual(task["destination"], destination)
        self.action(task, "accept")
        if any(t["patient_id"] == case["id"] and t["handoff"] for t in self.staff.state()["tasks"]):
            self.wait_for_dashboard(lambda s: any(t["id"] == task["id"] and t.get("phase") == "awaiting_pickup"
                                                  for t in s["tasks"]))
        self.action(task, "pickup")
        state = self.case_state(case)
        self.assertEqual((state["status"], state["location"], state["destination"]),
                         (moving, task["location"], destination))
        self.action(task, "deliver")
        self.assertEqual(self.case_state(case)["location"], destination)

    def configure_care(self, **options):
        return self.staff.send("/api/demo/care/settings", {
            "round_interval": 30, "round_min": 3, "round_max": 5, "observation_min": 60,
            "observation_max": 120, "postoperative_min": 90, "postoperative_max": 180,
            "abnormal_rate": 8, "surgery_rate": 5, **options,
        })

    def care_scenario(self, event, case=None, status=200):
        return self.staff.send("/api/demo/care/scenario", {"event": event, "patient": case["id"] if case else 0}, status)

    def doctor_job(self, role):
        return self.staff.state("staff", role)["doctor"]

    def review(self, role, action, outcome="continue", status=200, job=None):
        job = job or self.doctor_job(role)["review"]
        return self.staff.send(f"/api/staff/review/{job['patient_id']}", {
            "role": role, "instance": self.instance, "lease": job["lease"], "review_id": job["id"],
            "action": action, "outcome": outcome,
        }, status)

    def key(self, key, action="press", source="pc", client=None, status=200, browser=None, state=None):
        state = state or self.staff.state()
        return (browser or self.staff).send("/api/demo/controller", {
            "key": key, "action": action, "source": source, "client": client or "ac" * 16,
            "scene": state["scene"], "instance": state["instance"],
        }, status)

    def ward_transfer(self, case, destination):
        task = self.assigned_transport(case)
        self.assertEqual(task["destination"], destination)
        self.action(task, "accept")
        self.action(task, "pickup", status=409)
        self.wait_for_dashboard(lambda s: any(
            t["id"] == task["id"] and t["phase"] == "awaiting_pickup" for t in s["tasks"]))
        self.action(task, "pickup")
        self.action(task, "deliver", status=409)
        self.wait_for_dashboard(lambda s: any(
            t["id"] == task["id"] and t["phase"] == "awaiting_delivery" for t in s["tasks"]))
        self.action(task, "deliver")
        return task

    def request_supine(self, level=3):
        phone, case = self.register()
        nurse = next(n["id"] for n in self.staff.state()["staff"] if n["kind"] == "nurse" and n["status"] == "available")
        triage = self.start_triage(case, nurse)
        self.action(triage, "complete", level=level, needs_stretcher=True)
        return phone, case

    def test_transport_checks_both_arrivals_and_starts_nurse_return_at_rack(self):
        _, case = self.prepare_bed()
        task = self.assigned_transport(case)
        self.assertFalse(self.case_state(case)["needs_stretcher"])
        self.action(task, "accept")
        self.action(task, "pickup", status=409)
        self.assertEqual(self.case_state(case)["location"], "R2")
        self.action(task, "pickup")
        self.action(task, "deliver", status=409)
        self.assertEqual(self.case_state(case)["status"], "moving_bed")
        self.action(task, "deliver")
        _, next_case = self.register()
        state = self.wait_for_dashboard(lambda s: any(
            item["id"] == task["nurse"] and (item.get("return_movement") or {}).get("from") == "PARK"
            for item in s["staff"]))
        nurse = next(item for item in state["staff"] if item["id"] == task["nurse"])
        self.assertEqual(nurse["status"], "available")
        self.assertEqual(nurse["return_trolley"], 1)
        triage = self.start_triage(next_case, task["nurse"], wait=False)
        self.assertTrue(triage["from_return"])
        self.assertEqual(triage["origin"], "PARK")

    def test_stretcher_need_is_recorded_only_when_simulated_triage_completes(self):
        self.simulation("reset", seed=43, initial=7, interval=30, speed=4)
        state = self.staff.state()
        walk_ins = [p for p in state["patients"] if p["status"] == "triage" and not p["ambulance"]]
        self.assertTrue(walk_ins)
        self.assertTrue(all(not p["needs_stretcher"] for p in walk_ins))
        candidate = next(p for p in state["patients"] if p["code"] == "S07")
        self.assertGreater(candidate["level"], 1)
        self.simulation("start")
        done = self.wait_for_dashboard(lambda s: any(
            p["id"] == candidate["id"] and p["needs_stretcher"] for p in s["patients"]))
        patient = next(p for p in done["patients"] if p["id"] == candidate["id"])
        self.assertIn(patient["status"], {"waiting", "bay_reserved", "moving_bay", "room_reserved", "moving_room"})
        self.assertGreater(patient["triage_started_at_ms"], 0)

    def test_twenty_registrations_and_two_triage_walks(self):
        with ThreadPoolExecutor(max_workers=8) as workers:
            cases = [case for _, case in workers.map(lambda _: self.register(), range(20))]
        snapshot = self.staff.state()
        self.assertEqual({p["seat"] for p in snapshot["patients"]}, set(range(1, 21)))
        self.assertTrue(all(p["status"] == "triage" and p["location"] == "A" for p in snapshot["patients"]))
        first = self.start_triage(cases[0], "N01", wait=False)
        second = self.start_triage(cases[1], "N02", wait=False)
        self.assertEqual({first["location"], second["location"]}, {"TR01", "TR02"})
        self.assertEqual(first["status"], "en_route")
        self.action(first, "complete", status=409, level=3)
        self.start_triage(cases[2], "N03", status=409)
        self.wait_for_dashboard(lambda s: all(t["status"] == "arrived" for t in s["tasks"] if t["kind"] == "triage"))
        patient = self.case_state(cases[0])
        self.assertEqual(patient["location"], first["location"])
        self.assertGreaterEqual(patient["triage_started_at_ms"], patient["triage_arrived_at_ms"])
        self.assertEqual(sum(p["status"] == "triage" for p in self.staff.state()["patients"]), 18)

    def test_supine_cart_stays_with_patient_through_consultation_and_fixed_bed(self):
        self.resources(doctors=1)
        _, in_room = self.register()
        self.triage(in_room)
        self.visit(in_room, "start", doctor="D01")
        _, case = self.request_supine()
        parked = self.ward_transfer(case, "W01")
        still_waiting = self.case_state(case)
        self.assertEqual((still_waiting["location"], still_waiting["trolley"], still_waiting["posture"]),
                         ("W01", parked["trolley"], "lying"))
        snapshot = self.staff.state()
        self.assertEqual(snapshot["trolleys"][0]["status"], "occupied_waiting")
        self.assertTrue(any(n["id"] == parked["nurse"] and n["status"] == "available" for n in snapshot["staff"]))
        # Occupy the first porter so another nurse must take over the same trolley.
        bell = self.staff.send("/api/demo/bell", {})
        if bell["nurse"] != parked["nurse"]:
            _, blocker = self.register()
            self.start_triage(blocker, parked["nurse"], wait=False)
        self.visit(in_room, "finish", doctor="D01")
        transfer = self.ward_transfer(case, "R1")
        self.assertTrue(transfer["reuse_trolley"])
        self.assertNotEqual(parked["nurse"], transfer["nurse"])
        self.assertEqual(transfer["trolley"], parked["trolley"])
        self.assertEqual(self.staff.state()["waiting_bays"][0]["status"], "available")
        self.visit(case, "start", doctor="D01")
        self.assertEqual(self.staff.state()["trolleys"][0]["status"], "occupied_consultation")
        self.visit(case, "finish", outcome="bed", doctor="D01")
        to_bed = self.ward_transfer(case, "B01")
        self.assertEqual(to_bed["trolley"], parked["trolley"])
        self.assertIsNone(self.case_state(case)["trolley"])
        self.assertEqual(self.staff.state()["trolleys"][0]["status"], "returning")
        self.wait_for_dashboard(lambda s: s["trolleys"][0]["status"] == "available")

    def test_ten_occupied_trolleys_and_next_patient_waits(self):
        self.resources(doctors=1)
        self.configure_care(round_interval=180, abnormal_rate=0)
        self.addCleanup(self.configure_care)
        _, occupant = self.register()
        self.triage(occupant)
        self.visit(occupant, "start", doctor="D01")
        parked = []
        for i in range(10):
            _, case = self.request_supine()
            parked.append(self.ward_transfer(case, f"W{i + 1:02d}")["trolley"])
        self.assertEqual(len(set(parked)), 10)
        _, next_case = self.request_supine()
        snapshot = self.staff.state()
        self.assertEqual([t["status"] for t in snapshot["trolleys"]], ["occupied_waiting"] * 10)
        self.assertEqual(self.case_state(next_case)["waiting_for_stretcher"], "trolley")
        self.resources(doctors=1, trolleys=9, status=409)

    def test_waiting_round_can_assess_and_handoff_the_same_trolley(self):
        self.resources(doctors=1)
        self.configure_care(round_interval=1, abnormal_rate=0)
        self.addCleanup(self.configure_care)
        _, occupant = self.register()
        self.triage(occupant)
        self.visit(occupant, "start", doctor="D01")
        _, case = self.request_supine()
        parked = self.ward_transfer(case, "W01")
        snapshot = self.wait_for_dashboard(lambda s: any(t["kind"] == "waiting_round" for t in s["tasks"]))
        patrol = next(t for t in snapshot["tasks"] if t["kind"] == "waiting_round")
        self.assertEqual((patrol["location"], patrol["priority"]), ("W01", 4))
        self.action(patrol, "accept")
        self.action(patrol, "arrive", status=409)
        time.sleep(1.06)
        self.action(patrol, "arrive")
        self.action(patrol, "complete", assessment="critical")
        self.assertTrue(self.active_task(case, "support")["handoff"])
        transfer = self.ward_transfer(case, "ER01")
        self.assertEqual(transfer["trolley"], parked["trolley"])

    def test_reaper_escalates_supine_patient_using_original_cart(self):
        self.resources(doctors=1, er=1)
        self.configure_care(round_interval=180, abnormal_rate=0)
        self.addCleanup(self.configure_care)
        _, occupant = self.register()
        self.triage(occupant)
        self.visit(occupant, "start", doctor="D01")
        _, critical = self.register()
        self.triage(critical, 1)
        self.transfer(critical, "ER01", "moving_er")
        support = self.active_task(critical, "support", "ER01")
        self.action(support, "accept")
        self.action(support, "arrive")
        self.visit(critical, "start", doctor="D04")
        phone, case = self.request_supine()
        original = self.ward_transfer(case, "W01")
        self.simulation("reset", seed=43, initial=5, interval=30, speed=1)
        self.key("0")
        self.key("1")
        for _ in range(3):
            choice = self.key("3")
            if choice["target"] == case["id"]:
                break
            time.sleep(.13)
        self.assertEqual(choice["target"], case["id"])
        self.key("5")
        self.wait_for_dashboard(lambda s: math.hypot(
            (s["controller"]["x"] - 81.2) * 1.6, s["controller"]["y"] - 66.5) < 11)
        self.assertEqual(self.key("A")["attack_state"], "swinging")
        self.wait_for_dashboard(lambda s: s["controller"]["hit_patient"] == case["id"])
        aid = phone.state("patient")["task"]
        self.action(aid, "accept")
        self.action(aid, "arrive")
        self.action(aid, "complete", level=1)
        state = self.staff.state()
        self.assertEqual(self.case_state(case)["status"], "wait_er")
        self.assertEqual(state["waiting_bays"][0]["status"], "emergency")
        self.assertTrue(any(t["patient_id"] == case["id"] and t["waiting_support"] for t in state["tasks"]
                            if t["kind"] == "support"))
        self.assertEqual([cart["id"] for cart in state["trolleys"] if cart["patient_id"] == case["id"]],
                         [original["trolley"]])
        self.visit(critical, "finish", outcome="leave", doctor="D04")
        rescue = self.ward_transfer(case, "ER01")
        self.assertEqual(rescue["trolley"], original["trolley"])
        self.assertIsNone(self.case_state(case)["trolley"])
        self.assertEqual(self.staff.state()["waiting_bays"][0]["status"], "available")

    def test_controller_attack_waits_for_hit_and_then_for_medical_assessment(self):
        self.load("consult")
        phone, case = self.claim("P08")
        self.simulation("reset", seed=43, initial=5, interval=30, speed=1)
        scene = self.staff.state()
        self.key("1", browser=self.browser(), status=401)
        self.key("X", status=422)
        self.key("1", source="gpio", status=422)
        self.key("1")
        self.assertEqual(self.key("A")["attack_result"], "paused_or_hidden")
        self.key("0")
        self.key("3")
        time.sleep(.14)
        chosen = self.key("3")
        self.assertEqual(chosen["target"], case["id"])
        self.assertEqual(self.key("A")["attack_result"], "out_of_range")
        self.key("5")
        self.wait_for_dashboard(lambda s: s["controller"]["y"] < 44)
        swinging = self.key("A")
        self.assertEqual(swinging["attack_state"], "swinging")
        self.assertEqual(swinging["deteriorations"], 0)
        self.assertIsNone(phone.state("patient")["task"])
        paused = self.key("0")
        time.sleep(.55)
        self.assertEqual(self.staff.state()["controller"]["attack_at"], paused["attack_at"])
        self.assertIsNone(phone.state("patient")["task"])
        self.key("0")
        state = self.wait_for_dashboard(lambda s: s["controller"]["deteriorations"] == 1)
        controller = state["controller"]
        self.assertEqual(controller["hit_patient"], case["id"])
        self.assertEqual(self.case_state(case)["level"], 3)
        aid = phone.state("patient")["task"]
        self.assertEqual(aid["source"], "reaper")
        self.assertEqual(self.key("A")["attack_result"], "cooldown")
        self.visit(case, "finish", status=409)
        self.action(aid, "accept")
        self.action(aid, "arrive")
        self.action(aid, "complete", level=1, needs_bed=True)
        after = self.staff.state()
        self.assertEqual(self.case_state(case)["level"], 1)
        self.assertEqual(after["controller"]["completed"], 1)
        self.assertEqual(after["controller"]["responded"], 1)
        self.assertEqual(after["controller"]["target"], 0)
        self.assertEqual(self.case_state(case)["status"], "er_reserved")
        self.assertTrue(self.case_state(case)["needs_stretcher"])
        self.transfer(case, "ER01", "moving_er")
        self.simulation("reset", seed=43, initial=5)
        reset = self.staff.state()["controller"]
        self.assertNotIn("target", reset)
        self.assertNotIn("attacks", reset)
        self.assertNotIn("visible", reset)
        self.key("1", state=scene, status=409)

    def test_controller_deterioration_waits_for_current_transport_handoff(self):
        phone, case = self.prepare_bed()
        transport = self.assigned_transport(case)
        self.action(transport, "accept")
        self.action(transport, "pickup")
        self.simulation("reset", seed=43, initial=5, interval=30, speed=1)
        self.key("0")
        self.key("1")
        self.key("3")
        self.key("5")
        self.wait_for_dashboard(lambda s: math.hypot(
            (s["controller"]["x"] - 58) * 1.6, s["controller"]["y"] - 68) < 11)
        self.assertEqual(self.key("A")["attack_state"], "swinging")
        state = self.wait_for_dashboard(lambda s: s["controller"]["hit_patient"] == case["id"])
        aid = next(t for t in state["tasks"] if t["source"] == "reaper")
        self.assertEqual((aid["status"], aid["wait_reason"], aid["carrier"]),
                         ("queued", "safe_transfer", transport["nurse"]))
        self.assertEqual(len(aid["pending_position"]), 2)
        self.assertEqual(phone.send("/api/patient/help", {})["id"], aid["id"])
        still_riding = self.case_state(case)
        self.assertEqual((still_riding["status"], still_riding["location"], still_riding["destination"]),
                         ("moving_bed", "R2", "B01"))
        self.assertEqual(state["beds"][0]["status"], "reserved")
        self.action(transport, "deliver")
        state = self.wait_for_dashboard(lambda s: any(
            t["id"] == aid["id"] and t["status"] == "assigned" for t in s["tasks"]))
        aid = next(t for t in state["tasks"] if t["id"] == aid["id"])
        self.assertEqual(aid["location"], "B01")
        self.assertEqual(state["beds"][0]["status"], "occupied")
        self.assertTrue(any(t["id"] == transport["id"] and t["status"] == "returning" for t in state["tasks"]))
        self.action(aid, "accept")
        self.action(aid, "arrive")
        self.action(aid, "complete", assessment="critical")
        self.assertTrue(self.case_state(case)["needs_er"])

    def test_reaper_preempts_a_safe_task_when_all_nurses_are_working(self):
        self.load("consult")
        _, case = self.claim("P08")
        self.simulation("reset", seed=43, initial=5, interval=30, speed=1)
        self.simulation("event", event="rescue_preempt")
        routine = [t for t in self.staff.state()["tasks"] if t["kind"] == "escort"]
        self.assertEqual(len({t["nurse"] for t in routine}), 9)
        for task in routine:
            self.action(task, "accept" if task["status"] == "assigned" else "takeover")
        self.key("0")
        self.key("1")
        self.key("3")
        time.sleep(.14)
        self.key("3")
        self.key("5")
        self.wait_for_dashboard(lambda s: s["controller"]["y"] < 44)
        self.assertEqual(self.key("A")["attack_state"], "swinging")
        state = self.wait_for_dashboard(lambda s: s["controller"]["hit_patient"] == case["id"])
        assessment = next(t for t in state["tasks"] if t["source"] == "reaper")
        self.assertEqual((assessment["priority"], assessment["status"]), (1, "assigned"))
        suspended = next(t for t in state["tasks"] if t["id"] == assessment["preempted_task"])
        self.assertEqual((suspended["status"], suspended["interrupted_by"]), ("suspended", assessment["id"]))
        self.assertEqual(self.case_state(case)["level"], 3)
        self.action(assessment, "accept")
        active = self.active_task(case, "aid")
        self.assertTrue(active["approach"])
        self.action(assessment, "arrive")
        self.action(assessment, "complete", level=3)
        self.wait_for_dashboard(lambda s: any(t["id"] == suspended["id"] and
                                                t["status"] == "en_route" for t in s["tasks"]))

    def test_emergency_prefers_nearby_returning_nurse_over_station_preference(self):
        _, case = self.register()
        triage = self.start_triage(case, "N01")
        self.action(triage, "complete", level=3)
        aid = self.staff.send("/api/demo/bell", {})
        self.assertEqual(aid["nurse"], "N01")
        self.action(aid, "accept")
        accepted = next(t for t in self.staff.state()["tasks"] if t["id"] == aid["id"])
        self.assertTrue(accepted["from_return"])
        self.assertEqual(accepted["origin"], "TR01")
        self.assertGreater(accepted["approach_ms"], 0)

    def test_full_er_keeps_p0_ahead_of_two_sos_and_preserves_loaded_transport(self):
        self.resources(nurses=3, er=1, trolleys=3)
        _, observation = self.prepare_bed()
        self.transfer(observation, "B01", "moving_bed")
        _, current = self.register()
        self.triage(current, 1)
        self.transfer(current, "ER01", "moving_er")
        treatment = self.active_task(current, "support", "ER01")
        self.action(treatment, "accept")
        self.action(treatment, "arrive")
        self.visit(current, "start", doctor="D04")

        _, moving = self.prepare_bed()
        porter = self.assigned_transport(moving)
        self.action(porter, "accept")
        self.action(porter, "pickup")
        available = next(n["id"] for n in self.staff.state()["staff"]
                         if n["kind"] == "nurse" and n["status"] == "available")
        _, triage = self.register()
        handoff = self.start_triage(triage, available)
        self.action(handoff, "complete", level=1)
        phones = [self.register()[0] for _ in range(2)]
        sos = [phone.send("/api/patient/help", {}) for phone in phones]
        self.assertTrue(all((t["priority"], t["status"]) == (1, "queued") for t in sos))
        self.care_scenario("full_er", observation)
        p0 = self.active_task(observation, "support", "B01")
        self.assertEqual((p0["priority"], p0["status"], p0["wait_reason"]), (0, "queued", "er_full_staff"))
        self.assertEqual(self.active_task(moving, "transport")["status"], "picked_up")
        self.assertEqual(self.case_state(current)["status"], "resuscitating")

        self.action(porter, "deliver")
        assigned = self.wait_for_dashboard(lambda s: any(t["id"] == p0["id"] and t["status"] == "assigned" for t in s["tasks"]))
        tasks = {task["id"]: task for task in assigned["tasks"]}
        self.assertEqual(tasks[p0["id"]]["nurse"], porter["nurse"])
        self.assertTrue(all(tasks[t["id"]]["status"] == "queued" for t in sos))
        self.assertEqual(tasks[treatment["id"]]["status"], "arrived")
        nurses = [task["nurse"] for task in tasks.values() if task["nurse"]]
        self.assertEqual(len(nurses), len(set(nurses)))
        self.assertEqual(sum(c["id"] == porter["trolley"] for c in assigned["trolleys"]), 1)

    def test_keypad_hold_bounds_sources_and_special_events(self):
        phone, patient = self.prepare_bed()
        self.transfer(patient, "B01", "moving_bed")
        self.simulation("reset", seed=43, initial=5, interval=30, speed=1)
        self.key("0", source="virtual")
        summoned = self.key("1", source="virtual")
        self.key("1", "repeat")
        self.assertEqual(self.staff.state()["controller"]["last_key"], summoned["last_key"])
        self.assertEqual(self.key("7")["mode"], "patrol")
        start = self.key("6")["x"]
        time.sleep(.31)
        self.key("6", "repeat", client="ed" * 16)
        time.sleep(.06)
        # A repeat from the same control owner can advance the route after a long press.
        for _ in range(39):
            self.key("6", "repeat")
            time.sleep(.09)
        self.key("6", "release")
        time.sleep(.4)
        end = self.staff.state()["controller"]
        self.assertGreater(end["x"], start)
        self.assertEqual(end["x"], 97)
        self.assertEqual(end["mode"], "manual")
        self.key("6", "repeat")
        self.assertEqual(self.staff.state()["controller"]["last_key"], end["last_key"])
        self.key("9")
        self.assertFalse(self.staff.state()["controller"]["visible"])
        self.key("#")
        self.assertEqual(self.staff.state()["simulation"]["speed"], 2)
        self.key("*")
        self.assertEqual(self.staff.state()["simulation"]["speed"], 1)
        before = self.staff.state()["attendance"]["system_generated"]
        self.key("B")
        self.assertEqual(self.staff.state()["attendance"]["system_generated"], before + 1)
        self.key("B", "repeat")
        self.assertEqual(self.staff.state()["attendance"]["system_generated"], before + 1)
        self.assertTrue(any(p["ambulance"] and p["level"] == 1 for p in self.staff.state()["patients"]))
        self.key("D")
        observed = phone.state("patient")
        self.assertEqual(observed["task"]["source"], "controller")
        self.assertIsNone(observed["patient"]["follow_up"])
        self.assertEqual(observed["patient"]["location"], "B01")
        self.key("C")
        tasks = [t for t in self.staff.state()["tasks"] if t["source"] == "controller"]
        self.assertEqual(len({t["patient_id"] for t in tasks}), len(tasks))
        self.assertGreaterEqual(len(tasks), 2)
        self.assertLessEqual(len(tasks), 4)

    def test_triage_nurse_and_station_held_until_critical_pickup(self):
        self.resources(er=1, triage=1)
        _, current = self.register()
        self.triage(current, 1)
        self.transfer(current, "ER01", "moving_er")
        support = self.active_task(current, "support", "ER01")
        self.action(support, "accept")
        self.action(support, "arrive")
        self.visit(current, "start", doctor="D04")
        phone, critical = self.register()
        task = self.start_triage(critical)
        self.action(task, "complete", level=1)
        self.assertEqual(phone.state("patient")["patient"]["status"], "bay_reserved")
        self.assertTrue(self.active_task(critical, "triage")["handoff"])
        self.assertEqual(self.staff.state()["triage_stations"][0]["patient"], critical["code"])
        _, other = self.register()
        self.start_triage(other, "N02", status=409)
        self.visit(current, "finish", doctor="D04")
        transfer = self.assigned_transport(critical)
        self.assertNotEqual(transfer["nurse"], task["nurse"])
        self.action(transfer, "accept")
        self.action(transfer, "pickup", status=409)
        self.wait_for_dashboard(lambda state: any(t["id"] == transfer["id"] and
                                                 t["phase"] == "awaiting_pickup" for t in state["tasks"]))
        self.action(transfer, "pickup")
        self.start_triage(other, "N02")
        self.action(transfer, "deliver")
        self.assertIn("rescue_handoff", [entry["event"] for entry in phone.state("patient")["patient"]["care_history"]])

    def test_rounds_overdue_backup_nurse_and_primary_bedside_review(self):
        self.configure_care(round_min=1, round_max=1, abnormal_rate=0)
        self.addCleanup(self.configure_care)
        phone, first = self.prepare_bed()
        self.transfer(first, "B01", "moving_bed")
        _, second = self.prepare_bed()
        self.transfer(second, "B02", "moving_bed")
        self.care_scenario("rounds")
        a, b = [self.active_task(case, "round") for case in (first, second)]
        self.assertEqual(a["nurse"], "N09")
        self.assertNotEqual(a["nurse"], b["nurse"])
        self.assertGreaterEqual(self.staff.state()["care_statistics"]["overdue"], 2)
        self.action(a, "accept")
        self.action(a, "arrive", status=409)
        time.sleep(1.03)
        self.action(a, "arrive")
        self.action(a, "complete", assessment="review", status=409)
        time.sleep(1.03)
        self.action(a, "complete", assessment="review")
        self.assertEqual(phone.state("patient")["patient"]["primary_doctor_id"], "D02")
        self.assertIsNone(self.browser().state("patient")["patient"])
        self.assertGreater(self.case_state(first)["observation"]["last_round_at_ms"], 0)
        job = self.doctor_job("D02")["review"]
        self.assertEqual(job["patient_id"], first["id"])
        self.review("D03", "accept", job=job, status=409)
        self.assertEqual(self.staff.state()["clinic_schedule"]["rooms"][1]["stage"], "call_paused")
        self.resources(doctors=1, status=409)
        self.review("D02", "accept")
        self.review("D02", "arrive", status=409)
        self.wait_for_dashboard(lambda s: any(m["id"] == "D02" and m["review"]["ready"] for m in s["staff"]))
        self.review("D02", "arrive")
        self.review("D02", "start")
        before = self.case_state(first)["observation"]["remaining_ms"]
        extended = self.review("D02", "finish", "adjust")["observation"]["remaining_ms"]
        self.assertGreater(before, 30_000)
        self.assertGreaterEqual(extended, before + 29_500)
        self.wait_for_dashboard(lambda s: s["clinic_schedule"]["rooms"][1]["stage"] == "available")
        self.assertEqual(self.case_state(first)["status"], "bed")
        self.assertEqual(self.staff.state()["care_statistics"]["reviews"], 1)
        self.assertIn("follow_up_finished", [entry["event"] for entry in phone.state("patient")["patient"]["care_history"]])

    def test_unanswered_bedside_review_releases_room_and_is_delegated(self):
        phone, case = self.prepare_bed()
        self.transfer(case, "B01", "moving_bed")
        self.care_scenario("review", case)
        original = self.doctor_job("D02")["review"]
        self.assertEqual(original["stage"], "follow_up_pending")
        self.assertEqual(self.staff.state()["clinic_schedule"]["rooms"][1]["stage"], "call_paused")

        state = self.wait_for_dashboard(lambda s: any(
            m["id"] != "D02" and m.get("review") and m["review"]["patient_id"] == case["id"] for m in s["staff"]))
        proxy = next(m for m in state["staff"] if m.get("review") and m["review"]["patient_id"] == case["id"])
        self.assertEqual(proxy["review"]["id"], original["id"])
        self.assertNotEqual(proxy["review"]["lease"], original["lease"])
        self.assertEqual(state["clinic_schedule"]["rooms"][1]["stage"], "available")
        self.review("D02", "accept", status=409, job=original)
        self.review(proxy["id"], "accept", job=proxy["review"])
        patient = phone.state("patient")["patient"]
        self.assertEqual(patient["primary_doctor_id"], "D02")
        self.assertIn("follow_up_ack_timeout", [entry["event"] for entry in patient["care_history"]])

    def test_paused_automatic_bedside_review_yields_to_manual_er_request(self):
        self.resources(er=1)
        self.configure_care(round_interval=180, observation_min=180, observation_max=180,
                            abnormal_rate=0, surgery_rate=0)
        self.addCleanup(self.configure_care)
        # The initial five cases do not need ER, leaving D04 free after S06's transfer.
        self.simulation("reset", seed=43, initial=5, interval=30, speed=4)
        self.simulation("event", event="critical")
        self.simulation("start")
        state = self.wait_for_dashboard(lambda s: any(
            p["code"] == "S06" and p["status"] == "bed" and p["primary_doctor_id"] == "D04" for p in s["patients"]),
            timeout=28)
        observed = next(p for p in state["patients"] if p["code"] == "S06")
        self.simulation("configure", interval=30, speed=1)
        self.care_scenario("review", observed)
        self.wait_for_dashboard(lambda s: any(m["id"] == "D04" and m["duty"] == "moving_to_bed" for m in s["staff"]))
        paused = self.simulation("pause")
        frozen = self.doctor_job("D04")["movement"]
        self.assertTrue(frozen["simulated"])

        _, emergency = self.register()
        self.triage(emergency, 1)
        returning = self.wait_for_dashboard(lambda s: any(
            m["id"] == "D04" and m["duty"] == "returning" for m in s["staff"]))
        motion = next(m["movement"] for m in returning["staff"] if m["id"] == "D04")
        self.assertFalse(motion["simulated"])
        self.assertEqual((motion["from"], motion["to"]), (frozen["to"], frozen["from"]))
        state = self.wait_for_dashboard(lambda s: any(
            p["id"] == emergency["id"] and p["destination"] == "ER01" for p in s["patients"]))
        self.assertEqual(state["simulation"]["clock_ms"], paused["clock_ms"])
        self.assertFalse(state["simulation"]["running"])
        self.assertEqual(self.case_state(observed)["follow_up"]["stage"], "queued")
        self.assertEqual(self.case_state(emergency)["level"], 1)

    def test_review_can_pause_an_ordinary_consultation_and_resume_it(self):
        self.resources(doctors=1, er=1)
        _, bed = self.prepare_bed(doctor="D01")
        self.transfer(bed, "B01", "moving_bed")
        _, consultation = self.register()
        self.triage(consultation)
        self.visit(consultation, "start", doctor="D01")
        _, surgery = self.register()
        self.triage(surgery, 1)
        self.transfer(surgery, "ER01", "moving_er")
        er_support = self.active_task(surgery, "support", "ER01")
        self.action(er_support, "accept")
        self.action(er_support, "arrive")
        self.visit(surgery, "start", doctor="D04")
        self.visit(surgery, "finish", "surgery", doctor="D04")
        self.transfer(surgery, "OR01", "moving_or")
        or_support = self.active_task(surgery, "support", "OR01")
        self.action(or_support, "accept")
        self.action(or_support, "arrive")
        self.visit(surgery, "start", doctor="D06")
        _, blocker = self.register()
        self.triage(blocker, 1)
        self.transfer(blocker, "ER01", "moving_er")
        er_support = self.active_task(blocker, "support", "ER01")
        self.action(er_support, "accept")
        self.action(er_support, "arrive")
        self.visit(blocker, "start", doctor="D04")
        self.care_scenario("busy_consultation", bed)
        self.assertIsNone(self.doctor_job("D01")["review"])
        self.wait_for_dashboard(lambda s: any(m["id"] == "D01" and m["suspended_patient_id"] == consultation["id"]
                                             for m in s["staff"]), timeout=20)
        self.visit(consultation, "finish", doctor="D01", status=409)
        self.review("D01", "accept")
        time.sleep(1.05)
        self.review("D01", "arrive")
        self.review("D01", "start")
        self.review("D01", "finish")
        self.wait_for_dashboard(lambda s: s["clinic_schedule"]["rooms"][0]["stage"] == "consulting")
        self.assertEqual(self.case_state(consultation)["status"], "consulting")
        self.assertEqual(self.staff.state()["care_statistics"]["resumes"], 1)
        self.assertEqual(self.case_state(blocker)["status"], "resuscitating")
        self.assertEqual(self.case_state(surgery)["status"], "surgery")

    def test_nursing_help_and_repeat_crisis_hold_bed_until_pickup(self):
        self.resources(er=1)
        phone, patient = self.prepare_bed()
        self.transfer(patient, "B01", "moving_bed")
        _, blocker = self.register()
        self.triage(blocker, 1)
        self.transfer(blocker, "ER01", "moving_er")
        support = self.active_task(blocker, "support", "ER01")
        self.action(support, "accept")
        self.action(support, "arrive")
        self.visit(blocker, "start", doctor="D04")
        routine = phone.send("/api/patient/nursing-help", {})
        self.assertGreater(routine["priority"], 1)
        self.assertFalse(self.case_state(patient)["needs_er"])
        self.action(routine, "accept")
        self.action(routine, "arrive")
        self.action(routine, "complete", assessment="mild")
        self.staff.send(f"/api/staff/bed/{patient['id']}/release", {"role": "D02"}, status=409)
        sos = phone.send("/api/patient/help", {})
        self.action(sos, "accept")
        self.action(sos, "arrive")
        self.action(sos, "complete", assessment="critical")
        self.assertEqual(self.case_state(patient)["status"], "wait_er")
        self.assertTrue(self.active_task(patient, "support")["handoff"])
        self.assertEqual(self.staff.state()["beds"][0]["patient_id"], patient["id"])
        self.visit(blocker, "finish", doctor="D04")
        self.transfer(patient, "ER01", "moving_er")
        self.assertEqual(self.staff.state()["beds"][0]["status"], "available")
        self.assertEqual(self.staff.state()["care_statistics"]["repeat_er"], 1)

    def test_five_transport_crews_and_active_trolley_cannot_be_disabled(self):
        tasks = []
        for _ in range(5):
            _, case = self.prepare_bed()
            task = self.assigned_transport(case)
            self.action(task, "accept")
            self.action(task, "pickup")
            tasks.append(task)
        self.assertEqual({task["trolley"] for task in tasks}, {"T01", "T02", "T03", "T04", "T05"})
        self.assertEqual(len({task["nurse"] for task in tasks}), 5)
        self.resources(trolleys=4, status=409)
        self.assertEqual(len([s for s in self.staff.state()["staff"] if s["kind"] == "nurse"]), 9)

    def test_emergency_suspends_and_resumes_in_progress_round(self):
        self.resources(nurses=3)
        self.configure_care(round_min=3, round_max=3)
        self.addCleanup(self.configure_care)
        cases = []
        for i in range(1, 4):
            _, case = self.prepare_bed()
            self.transfer(case, f"B{i:02d}", "moving_bed")
            cases.append(case)
        self.care_scenario("rounds")
        self.wait_for_dashboard(lambda s: len([t for t in s["tasks"] if t["kind"] == "round" and
                                                 t["status"] == "assigned"]) == 3)
        rounds = [self.active_task(case, "round") for case in cases]
        for task in rounds:
            self.action(task, "accept")
        time.sleep(1.05)
        for task in rounds:
            self.action(task, "arrive")
        phone, _ = self.register()
        emergency = phone.send("/api/patient/help", {})
        self.assertEqual(emergency["status"], "assigned")
        suspended = next(t for t in self.staff.state()["tasks"] if t["kind"] == "round" and t["status"] == "suspended")
        self.assertIn(suspended["id"], {task["id"] for task in rounds})
        self.assertGreater(suspended["remaining_ms"], 0)
        self.action(emergency, "accept")
        self.action(emergency, "arrive")
        self.action(emergency, "complete")
        self.wait_for_dashboard(lambda s: any(t["id"] == suspended["id"] and t["status"] == "en_route" for t in s["tasks"]))
        self.assertGreaterEqual(self.staff.state()["performance"]["resumed"], 1)

    def test_dual_er_beds_and_surgery_through_recovery(self):
        first_phone, first = self.register()
        self.assertEqual(self.triage(first, 1)["destination"], "ER01")
        _, second = self.register()
        self.assertEqual(self.triage(second, 1)["destination"], "ER02")
        self.transfer(first, "ER01", "moving_er")
        _, waiting = self.register()
        triage = self.start_triage(waiting)
        self.action(triage, "complete", level=2, needs_er=True)
        pending = self.case_state(waiting)
        self.assertEqual(pending["status"], "bay_reserved")
        self.assertTrue(pending["needs_stretcher"])
        self.assertTrue(pending["destination"].startswith("W"))
        self.assertFalse(self.case_state(first)["ambulance"])
        self.resources(er=1, status=409)
        self.visit(first, "start", doctor="D04", status=409)
        support = self.active_task(first, "support", "ER01")
        self.action(support, "accept")
        self.action(support, "arrive")
        self.visit(first, "start", doctor="D05", status=409)
        self.assertEqual(self.visit(first, "start", doctor="D04")["status"], "resuscitating")
        self.action(support, "complete", status=409)
        self.visit(first, "finish", "surgery", doctor="D04")
        self.assertEqual(self.case_state(first)["location"], "ER01")
        self.transfer(waiting, pending["destination"], "moving_bay")
        waiting_support = self.active_task(waiting, "support")
        self.action(waiting_support, "accept")
        self.action(waiting_support, "arrive")
        self.action(waiting_support, "complete")
        self.transfer(first, "OR01", "moving_or")
        self.assertEqual(self.case_state(waiting)["destination"], "ER01")
        self.assertEqual(self.case_state(second)["destination"], "ER02")

        support = self.active_task(first, "support", "OR01")
        self.action(support, "accept")
        self.action(support, "arrive")
        self.assertEqual(self.visit(first, "start", doctor="D06")["status"], "surgery")
        self.visit(first, "finish", "bed", doctor="D06")
        self.transfer(first, "B01", "moving_bed")
        self.assertEqual(first_phone.state("patient")["patient"]["status"], "recovery")
        self.assertEqual(first_phone.state("patient")["patient"]["primary_doctor_id"], "D06")
        self.staff.send(f"/api/staff/bed/{first['id']}/release", {"role": "N07"}, status=403)
        self.care_scenario("postoperative", first)
        self.wait_for_dashboard(lambda s: any(m["id"] == "D06" and m["review"] for m in s["staff"]))
        self.assertEqual(self.doctor_job("D06")["review"]["patient_id"], first["id"])
        self.review("D06", "accept")
        time.sleep(1.06)
        self.review("D06", "arrive")
        self.review("D06", "start")
        self.review("D06", "finish", "discharge")
        final = self.staff.state()
        self.assertEqual(self.case_state(first)["status"], "discharged")
        report = next(r for r in final["emergencies"] if r["patient"] == first["code"])
        self.assertEqual(report["stage"], "done")
        self.assertTrue({"er_reserved", "resuscitating", "or_reserved", "surgery", "observation", "done"}
                        <= report["timeline"].keys())

    def test_en_route_preemption_keeps_checkpoint_and_rejects_stale_lease(self):
        self.resources(nurses=3, trolleys=1)
        self.simulation("reset", initial=5)
        self.simulation("event", event="rescue_preempt")
        escorts = [t for t in self.staff.state()["tasks"] if t["kind"] == "escort"]
        self.assertEqual(len(escorts), 3)
        for task in escorts:
            if task["status"] == "assigned":
                self.action(task, "accept")
            else:
                self.action(task, "takeover")
        phone, case = self.register()
        aid = phone.send("/api/patient/help", {})
        self.assertEqual(aid["priority"], 1)
        self.assertEqual(self.case_state(case)["level"], 3)
        suspended = next(t for t in self.staff.state()["tasks"] if t["status"] == "suspended")
        previous = next(t for t in escorts if t["id"] == suspended["id"])
        self.assertEqual(suspended["suspended_from"], "en_route")
        self.assertIsNotNone(suspended["checkpoint"])
        self.assertNotEqual(suspended["lease"], previous["lease"])
        self.action(previous, "arrive", status=409)
        self.action(aid, "accept")
        self.action(aid, "arrive")
        self.action(aid, "complete", level=4)
        resumed = self.wait_for_dashboard(lambda state: any(t["id"] == previous["id"] and
                                           t["status"] == "en_route" for t in state["tasks"]))
        current = next(t for t in resumed["tasks"] if t["id"] == previous["id"])
        self.assertEqual(current["patient_id"], previous["patient_id"])
        self.assertNotEqual(current["lease"], previous["lease"])
        self.assertEqual(resumed["performance"]["resumed"], 1)
        owners = [t["nurse"] for t in resumed["tasks"] if t["nurse"]]
        self.assertEqual(len(owners), len(set(owners)))

    def test_empty_trolley_parks_before_rescue_and_reassigns_safely(self):
        self.resources(nurses=3, trolleys=1)
        _, patient = self.prepare_bed()
        transfer = self.assigned_transport(patient)
        waiting = [self.register()[1] for _ in range(2)]
        phone, _ = self.register()
        self.action(transfer, "accept")
        self.wait_for_dashboard(lambda state: any(t["id"] == transfer["id"] and t.get("phase") == "to_patient"
                                                  for t in state["tasks"]))
        # Both triage crews have just left for their stations. Waiting for each to arrive
        # sequentially could make the first assessment eligible for safe preemption.
        for case, role in zip(waiting, ("N01", "N02")):
            self.start_triage(case, role, wait=False)
        aid = phone.send("/api/patient/help", {})
        self.assertEqual(aid["status"], "queued")
        self.assertEqual(aid["wait_reason"], "safety_parking")
        snapshot = self.staff.state()
        park = next(t for t in snapshot["tasks"] if t["id"] == transfer["id"])
        self.assertEqual((park["status"], park["trolley"]), ("parking_cart", transfer["trolley"]))
        self.action(transfer, "pickup", status=409)
        snapshot = self.wait_for_dashboard(lambda s: any(t["id"] == aid["id"] and t["status"] == "assigned"
                                                         for t in s["tasks"]))
        current = {t["id"]: t for t in snapshot["tasks"]}
        self.assertEqual(current[transfer["id"]]["status"], "suspended")
        trolley = snapshot["trolleys"][0]
        self.assertEqual((trolley["status"], trolley["task_id"], trolley["parking_task_id"]),
                         ("parked_corridor", transfer["id"], transfer["id"]))
        self.assertIn(trolley["location"], {"CP01", "CP02", "CP03"})
        self.assertEqual(snapshot["beds"][0]["status"], "reserved")
        for step in ("accept", "arrive", "complete"):
            self.action(current[aid["id"]], step)
        snapshot = self.wait_for_dashboard(lambda s: any(t["id"] == transfer["id"] and t["status"] == "en_route"
                                                         for t in s["tasks"]))
        resumed = next(t for t in snapshot["tasks"] if t["id"] == transfer["id"])
        self.assertEqual(resumed["trolley"], transfer["trolley"])
        self.assertEqual(resumed["cart_origin"], trolley["location"])
        self.assertNotEqual(resumed["lease"], transfer["lease"])
        for step in ("pickup", "deliver"):
            self.action(resumed, step)
        final = self.wait_for_dashboard(lambda s: s["trolleys"][0]["status"] == "available")
        self.assertEqual(final["beds"][0]["status"], "occupied")

    def test_confirmed_emergency_can_use_the_only_parked_cart(self):
        self.resources(nurses=3, trolleys=1)
        _, waiting = self.prepare_bed()
        original = self.assigned_transport(waiting)
        triage = [self.register()[1] for _ in range(2)]
        caller, emergency = self.register()
        self.action(original, "accept")
        self.wait_for_dashboard(lambda s: any(t["id"] == original["id"] and t["phase"] == "to_patient" for t in s["tasks"]))
        for case, nurse in zip(triage, ("N01", "N02")):
            self.start_triage(case, nurse, wait=False)
        aid = caller.send("/api/patient/help", {})
        state = self.wait_for_dashboard(lambda s: any(t["id"] == aid["id"] and t["status"] == "assigned" for t in s["tasks"]))
        current = next(t for t in state["tasks"] if t["id"] == aid["id"])
        bay = state["trolleys"][0]["location"]
        self.action(current, "accept")
        self.action(current, "arrive")
        self.action(current, "complete", level=1)

        transfer = self.assigned_transport(emergency)
        self.assertEqual((transfer["priority"], transfer["trolley"], transfer["cart_origin"]),
                         (0, original["trolley"], bay))
        state = self.staff.state()
        self.assertEqual(state["trolleys"][0]["task_id"], transfer["id"])
        self.assertEqual(state["trolleys"][0]["parking_task_id"], original["id"])
        self.assertIsNone(self.active_task(waiting, "transport")["trolley"])
        self.assertEqual(state["beds"][0]["status"], "reserved")

    def test_mixed_load_keeps_phone_cases_and_exclusive_resources(self):
        self.resources(nurses=5, doctors=2, er=1, triage=2, beds=4, trolleys=2)
        self.simulation("start", seed=47, initial=30, interval=2, speed=4)
        self.simulation("event", event="operation")

        def register_and_call(_):
            phone, patient = self.register()
            self.assertEqual(phone.send("/api/patient/help", {})["patient_id"], patient["id"])
            return patient["id"]

        with ThreadPoolExecutor(max_workers=8) as clients:
            people = set(clients.map(register_and_call, range(14)))

        started = time.monotonic()
        while time.monotonic() - started < 8:
            state = self.staff.state()
            self.assertTrue(state["online"])
            self.assertTrue(people <= {p["id"] for p in state["patients"]})
            for key in ("nurse", "trolley"):
                active = [t[key] for t in state["tasks"] if t.get(key)]
                self.assertEqual(len(active), len(set(active)), (key, state["revision"]))
            transporting = [t["patient_id"] for t in state["tasks"]
                            if t["kind"] == "transport" and t["status"] != "returning"]
            self.assertEqual(len(transporting), len(set(transporting)))
            treatments = [r["patient"] for r in state["clinic_schedule"]["rooms"]
                          if r["stage"] in {"consulting", "resuscitating", "surgery"}]
            self.assertEqual(len(treatments), len(set(treatments)))
            self.assertEqual(state["capacity"]["er"], 1)
            time.sleep(.08)
        self.reset_when_safe(initial=5, seed=47)
        self.assertTrue(people <= {p["id"] for p in self.staff.state()["patients"]})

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
            self.assertEqual((task["nurse"], task["location"], task["status"]), ("N06", "A", "assigned"))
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
            self.assertEqual(other_nurse_phone.state("staff", "N06")["tasks"][0]["id"], task["id"])
            await_feed(patient_feed, lambda state: (state.get("task") or {}).get("status") == "en_route")
            arrived = self.action(task, "arrive")
            self.assertIsInstance(arrived["travel_seconds"], int)
            await_feed(patient_feed, lambda state: (state.get("task") or {}).get("status") == "arrived")
            self.action(task, "complete")
            snapshot = await_feed(patient_feed, lambda state: (state.get("task") or {}).get("status") == "done")
            self.assertEqual(snapshot["patient"]["level"], 0)
            events = self.staff.state()["events"]
            self.assertEqual(sum("已接單並出發" in event["message"] for event in events), 1)

    def test_dashboard_emergency_retains_source_and_needs_assessment(self):
        _, case = self.register()
        path = f"/api/demo/emergency/{case['id']}"
        self.browser().send(path, {}, status=401)
        task = self.staff.send(path, {})
        self.assertEqual((task["source"], task["priority"]), ("dashboard", 1))
        self.assertEqual(self.staff.send(path, {})["id"], task["id"])
        self.assertEqual(self.case_state(case)["emergency_state"], "emergency_pending")
        self.assertFalse(self.case_state(case)["needs_er"])
        self.action(task, "accept")
        self.action(task, "arrive")
        self.action(task, "complete", level=2, needs_er=True)
        self.assertTrue(self.case_state(case)["needs_er"])
        self.assertEqual(self.case_state(case)["destination"], "ER01")

    def test_simulated_site_bell_requires_arrival_before_linking(self):
        patient, waiting = self.claim_after_consult_load()
        task = self.staff.send("/api/demo/bell", {})
        self.assertEqual((task["location"], task["patient"], task["kind"]), ("A", None, "site"))
        self.assertEqual(self.staff.send("/api/demo/bell", {})["id"], task["id"])
        self.action(task, "link", patient=waiting["id"], status=409)
        self.action(task, "accept")
        self.action(task, "arrive")
        self.assertEqual(self.staff.state("staff", task["nurse"])["nearby"][0]["code"], "P06")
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

    def test_critical_confirmation_stops_a_walk_and_routes_the_cart_to_that_point(self):
        self.resources(doctors=1, er=1)
        _, consulting = self.register()
        self.triage(consulting)
        self.visit(consulting, "start", doctor="D01")
        _, walking = self.register()
        self.triage(walking)
        bell = self.staff.send("/api/demo/bell", {})
        self.action(bell, "accept")
        self.action(bell, "arrive")
        self.visit(consulting, "finish", doctor="D01")
        self.assertEqual(self.case_state(walking)["status"], "called")
        self.action(bell, "link", patient=walking["id"])
        self.action(bell, "complete", level=1)
        stopped = self.case_state(walking)
        self.assertEqual((stopped["status"], stopped["destination"]), ("er_reserved", "ER01"))
        self.assertIsNone(stopped["movement"])
        original = self.assigned_transport(walking)
        self.assertEqual(original["cart_approach"][-1], stopped["stop_position"])
        self.assertEqual(original["loaded_path"][0], stopped["stop_position"])
        self.assertEqual(self.case_state(walking)["stop_position"], stopped["stop_position"])
        self.transfer(walking, "ER01", "moving_er")
        self.assertNotIn("stop_position", self.case_state(walking))

    def test_sitting_phone_site_and_reaper_patients_share_the_critical_waiting_bay_route(self):
        self.resources(doctors=1, er=1)
        _, consulting = self.register()
        self.triage(consulting)
        self.visit(consulting, "start", doctor="D01")
        _, occupying = self.register()
        self.triage(occupying, 1)
        self.transfer(occupying, "ER01", "moving_er")
        support = self.active_task(occupying, "support", "ER01")
        self.action(support, "accept")
        self.action(support, "arrive")
        self.visit(occupying, "start", doctor="D04")

        parked_carts = []
        for source, bay in (("mobile", "W10"), ("demo_bell", "W09"), ("reaper", "W08")):
            with self.subTest(source=source):
                phone, case = self.register()
                eligible = self.triage(case)
                self.assertEqual((eligible["location"], eligible["posture"], eligible["status"]),
                                 ("A", "sitting", "waiting"))
                if source == "mobile":
                    aid = phone.send("/api/patient/help", {})
                elif source == "demo_bell":
                    aid = self.staff.send("/api/demo/bell", {})
                else:
                    self.simulation("reset", seed=43, initial=5, interval=30, speed=1)
                    self.key("0")
                    self.key("1")
                    for _ in range(12):
                        if self.key("3")["target"] == case["id"]:
                            break
                        time.sleep(.13)
                    else:
                        self.fail("Could not select the sitting patient through the controller")
                    self.key("5")
                    for _ in range(45):
                        time.sleep(.15)
                        if self.key("A")["attack_state"] == "swinging":
                            break
                    else:
                        self.fail("Tracking did not bring the selected patient into range")
                    self.wait_for_dashboard(lambda state: state["controller"]["hit_patient"] == case["id"])
                    self.assertEqual(self.case_state(case)["level"], eligible["level"])
                    aid = phone.state("patient")["task"]
                self.assertEqual(aid["source"], source)
                self.action(aid, "accept")
                self.action(aid, "arrive")
                if source == "demo_bell":
                    self.action(aid, "link", patient=case["id"])
                self.action(aid, "complete", level=1)
                confirmed = self.case_state(case)
                self.assertEqual((confirmed["status"], confirmed["location"], confirmed["destination"]),
                                 ("bay_reserved", "A", bay))
                self.assertTrue(confirmed["needs_stretcher"])
                self.assertTrue(confirmed["needs_er"])
                original = self.assigned_transport(case)
                self.assertEqual(original["priority"], 0)
                self.transfer(case, bay, "moving_bay")
                parked = self.case_state(case)
                self.assertEqual((parked["status"], parked["trolley"], parked["posture"]),
                                 ("wait_er", original["trolley"], "lying"))
                state = self.staff.state()
                critical = next(p for p in state["critical_cases"] if p["patient_id"] == case["id"])
                self.assertEqual((critical["er_full"], critical["wait_reason"]), (True, "er_full"))
                self.assertNotIn(case["id"], [p["patient_id"] for p in state["clinic_schedule"]["queues"]["general"]])
                parked_carts.append((case, original["trolley"]))

        self.assertEqual(len(parked_carts), 3)
        self.visit(occupying, "finish", doctor="D04")
        case, cart = parked_carts[0]
        next_transfer = self.assigned_transport(case)
        self.assertEqual((next_transfer["destination"], next_transfer["trolley"]), ("ER01", cart))
        self.transfer(case, "ER01", "moving_er")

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
        self.assertEqual(visiting["wait_seconds"], 0)
        timing = visiting["timing"]
        self.assertGreaterEqual(timing["consultation_started_at_ms"] - timing["registered_at_ms"], 1000)
        self.assertIsNotNone(timing["emergency_requested_at_ms"])
        self.assertIsNone(timing["confirmed_critical_at_ms"])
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
        self.assertEqual((task["location"], task["nurse"], other["nurse"]), ("R2", "N06", "N07"))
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
        escorts = {t["id"]: t for t in self.staff.state()["tasks"] if t["kind"] == "escort"}
        task = patient.send("/api/patient/help", {})
        self.action(escorts[task["preempted_task"]], "accept", status=409)
        snapshot = self.staff.state()
        self.assertTrue(any("一般帶位" in e["message"] and "暫停" in e["message"] for e in snapshot["events"]))
        self.assertEqual(sum(t["kind"] == "escort" and t["status"] == "suspended" for t in snapshot["tasks"]), 1)
        self.action(task, "accept")
        self.action(task, "arrive")
        for _ in range(8):
            phone, _ = self.register()
            aid = phone.send("/api/patient/help", {})
            self.action(aid, "accept")
            self.action(aid, "arrive")
        second, _ = self.register()
        third, _ = self.register()
        queued = second.send("/api/patient/help", {})
        self.assertEqual(queued["status"], "queued")
        self.assertEqual(third.send("/api/patient/help", {})["status"], "queued")
        self.action(task, "complete")
        snapshot = self.staff.state("staff", task["nurse"])
        self.assertEqual(snapshot["tasks"][0]["id"], queued["id"])
        self.assertEqual(third.state("patient")["task"]["status"], "queued")

    def test_ack_timer_rejects_old_assignment(self):
        patient, _ = self.register()
        task = patient.send("/api/patient/help", {})
        with patient.ws("patient") as monitor:
            changed = await_feed(monitor, lambda state: (state.get("task") or {}).get("nurse") == "N07")["task"]
        self.assertEqual(changed["id"], task["id"])
        self.assertNotEqual(changed["lease"], task["lease"])
        self.action(task, "accept", status=409)
        self.action(changed, "accept")
        self.assertTrue(any("接單逾時" in e["message"] for e in self.staff.state()["events"]))

    def test_full_beds_and_next_patient_allocated_on_release(self):
        cases = []
        for index in range(10):
            _, case = self.prepare_bed()
            task = self.assigned_transport(case)
            self.assertEqual(self.case_state(case)["status"], "bed_reserved")
            self.action(task, "accept")
            self.action(task, "pickup")
            self.action(task, "deliver")
            self.assertEqual(self.case_state(case)["status"], "bed")
            cases.append(case)
        _, first = self.prepare_bed()
        _, second = self.prepare_bed("D01")
        self.assertEqual([(self.case_state(p)["status"], self.case_state(p)["location"])
                          for p in (first, second)], [("wait_bed", "R2"), ("wait_bed", "R1")])
        self.staff.send(f"/api/staff/bed/{cases[0]['id']}/release", {"role": "D02"})
        snapshot = self.staff.state()
        self.assertEqual((snapshot["beds"][0]["patient_id"], snapshot["beds"][0]["status"]),
                         (first["id"], "reserved"))
        self.assertEqual(self.case_state(second)["status"], "wait_bed")
        self.assertEqual(len({b["patient_id"] for b in snapshot["beds"]}), 10)

    def test_triage_lock_and_duplicate_transport_from_two_phones(self):
        patient, case = self.register()
        second_phone = self.browser()
        second_phone.login()
        with ThreadPoolExecutor(max_workers=2) as pool:
            a = pool.submit(self.start_triage, case)
            b = pool.submit(self.start_triage, case, "N01", second_phone)
            triage = a.result()
            self.assertEqual(triage["id"], b.result()["id"])
        self.start_triage(case, role="N04", status=409)
        self.assertEqual(self.case_state(case)["status"], "triaging")
        _, other = self.register()
        self.start_triage(other, status=409)
        self.action(triage, "complete", role="N04", status=409)
        self.action(triage, "complete", level=2, needs_bed=True)
        self.action(triage, "complete", client=second_phone, level=5)
        self.assertEqual(self.case_state(case)["level"], 2)
        self.visit(case, "start")
        self.visit(case, "finish", "bed")
        task = self.assigned_transport(case)
        self.assertEqual((task["location"], task["destination"], task["trolley"]), ("R2", "B01", "T01"))
        self.action(task, "pickup", status=409)
        self.action(task, "accept")
        self.action(task, "deliver", status=409)
        with patient.ws("patient") as feed:
            for action, status in (("pickup", "moving_bed"), ("deliver", "bed")):
                with ThreadPoolExecutor(max_workers=2) as pool:
                    first = pool.submit(self.action, task, action)
                    other_click = pool.submit(self.action, task, action, client=second_phone)
                    self.assertEqual(first.result()["status"], other_click.result()["status"])
                event = await_feed(feed, lambda state: (state.get("patient") or {}).get("status") == status)
                self.assertEqual(event["patient"]["location"], "R2" if status == "moving_bed" else "B01")
                self.assertEqual(event["patient"]["destination"], "B01" if status == "moving_bed" else None)
                if status == "moving_bed":
                    aid = patient.send("/api/patient/help", {})
                    self.assertEqual(aid["status"], "queued")
        snapshot = self.staff.state()
        self.assertEqual(snapshot["beds"][0]["status"], "occupied")
        assigned_aid = next(t for t in snapshot["tasks"] if t["id"] == aid["id"])
        self.assertEqual((assigned_aid["status"], assigned_aid["location"]), ("assigned", "B01"))
        self.assertEqual(sum("開始檢傷 P07" in e["message"] for e in snapshot["events"]), 1)
        self.assertEqual(sum("接到 P07" in e["message"] for e in snapshot["events"]), 1)
        self.assertEqual(sum("確認 P07 入住" in e["message"] for e in snapshot["events"]), 1)

    def test_all_trolleys_in_use_until_return_and_started_work_is_protected(self):
        self.resources(nurses=5, trolleys=3)
        work = []
        for _ in range(3):
            _, case = self.prepare_bed()
            task = self.assigned_transport(case)
            self.action(task, "accept")
            self.action(task, "pickup")
            work.append(task)
        self.assertEqual({task["trolley"] for task in work}, {"T01", "T02", "T03"})
        _, waiting = self.prepare_bed()
        snapshot = self.staff.state()
        queued = next(t for t in snapshot["tasks"] if t["patient_id"] == waiting["id"])
        self.assertEqual((queued["status"], queued["trolley"], queued["waiting_for_trolley"]),
                         ("queued", None, True))
        free = [n["id"] for n in snapshot["staff"] if n["kind"] == "nurse" and n["status"] == "available"]
        _, triage_case = self.register()
        triage = self.start_triage(triage_case, free[0])
        urgent_phone, _ = self.register()
        aid = urgent_phone.send("/api/patient/help", {})
        self.assertEqual(aid["nurse"], free[1])
        urgent_phone_2, _ = self.register()
        self.assertEqual(urgent_phone_2.send("/api/patient/help", {})["status"], "queued")
        unchanged = {t["id"]: t["status"] for t in self.staff.state()["tasks"]}
        self.assertEqual(unchanged[triage["id"]], "arrived")
        self.assertTrue(all(unchanged[t["id"]] == "picked_up" for t in work))
        self.action(work[0], "deliver")
        returning = self.staff.state()
        self.assertEqual({t["id"]: t["status"] for t in returning["trolleys"][:3]},
                         {task["trolley"]: "returning" if i == 0 else "transporting" for i, task in enumerate(work)})
        porter = next(t for t in returning["tasks"] if t["id"] == work[0]["id"])
        self.assertIn(porter["status"], {"returning", "parking_cart"})
        self.action(triage, "complete", level=3)
        self.action(aid, "accept")
        self.action(aid, "arrive")
        self.action(aid, "complete")
        second = urgent_phone_2.state("patient")["task"]
        for step in ("accept", "arrive", "complete"):
            self.action(second, step)
        assigned = self.assigned_transport(waiting)
        self.assertEqual(assigned["trolley"], work[0]["trolley"])

    def test_preempted_transport_releases_trolley_and_keeps_bed_reservation(self):
        self.resources(nurses=3)
        _, case = self.prepare_bed()
        task = self.assigned_transport(case)
        locked = []
        for role in ("N01", "N02"):
            _, other = self.register()
            locked.append(self.start_triage(other, role, wait=False))
        phone, _ = self.register()
        aid = phone.send("/api/patient/help", {})
        self.assertEqual(aid["nurse"], task["nurse"])
        snapshot = self.staff.state()
        queued = next(t for t in snapshot["tasks"] if t["id"] == task["id"])
        self.assertEqual((queued["status"], queued["trolley"]), ("suspended", None))
        self.assertEqual(snapshot["trolleys"][0]["status"], "available")
        self.assertEqual(snapshot["beds"][0]["status"], "reserved")
        self.action(task, "accept", status=409)
        self.wait_for_dashboard(lambda s: any(t["id"] == locked[0]["id"] and t["status"] == "arrived" for t in s["tasks"]))
        self.action(locked[0], "complete", level=3)
        self.action(aid, "accept")
        self.action(aid, "arrive")
        self.action(aid, "complete")
        reassigned = self.assigned_transport(case)
        self.assertEqual(reassigned["id"], task["id"])
        self.assertNotEqual(reassigned["lease"], task["lease"])

    def test_triage_priority_and_longer_current_wait(self):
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
        time.sleep(.015)
        self.triage(first, 4)
        self.triage(urgent, 2)
        self.visit(full[0], "finish")
        self.assertEqual(self.staff.state("staff", "D02")["room"]["patient_id"], urgent["id"])
        self.visit(full[1], "finish", doctor="D01")
        self.assertEqual(self.staff.state("staff", "D01")["room"]["patient_id"], second["id"])

    def test_clinic_forecast_updates_over_websocket_without_pinning_patients(self):
        current = {}
        for doctor in ("D02", "D01", "D03"):
            _, case = self.register()
            self.triage(case)
            self.visit(case, "start", doctor=doctor)
            current[doctor] = case
        _, early = self.register()
        _, priority = self.register()
        phone, raised = self.register()
        self.triage(raised, 4)
        time.sleep(.015)
        self.triage(priority, 3)
        self.triage(early, 4)

        def queue_of(state):
            return state.get("clinic_schedule", {}).get("queues", {}).get("general", [])

        def rows(snapshot):
            return [(row["rank"], row["patient"], row["level"], row["projected_room"])
                    for row in queue_of(snapshot)]

        def room(snapshot, location):
            return next(item for item in snapshot["clinic_schedule"]["rooms"] if item["location"] == location)

        with self.browser().ws("dashboard") as monitor:
            snapshot = await_feed(monitor, lambda s: len(queue_of(s)) == 3)
            self.assertEqual(rows(snapshot), [(1, priority["code"], 3, "R2"), (2, raised["code"], 4, "R1"),
                                               (3, early["code"], 4, "R3")])
            self.assertEqual((room(snapshot, "R2")["patient"], room(snapshot, "R2")["next_patient"],
                              room(snapshot, "R2")["waiting_count"]), (current["D02"]["code"], priority["code"], 1))
            self.assertEqual(room(snapshot, "ER01")["stage"], "standby")
            self.assertIsNone(self.case_state(raised)["destination"])
            timed = await_feed(monitor, lambda s: room(s, "R2")["consultation_seconds"] >= 1)
            self.assertEqual(room(timed, "R2")["stage"], "consulting")
            self.assertGreaterEqual(queue_of(timed)[0]["wait_seconds"], 1)

            aid = phone.send("/api/patient/help", {})
            held = await_feed(monitor, lambda s: any(row["hold"] == "aid" for row in queue_of(s)))
            self.assertIsNone(next(row for row in queue_of(held) if row["patient_id"] == raised["id"])["projected_room"])
            self.action(aid, "accept")
            self.action(aid, "arrive")
            self.action(aid, "complete", level=2)
            promoted = await_feed(monitor, lambda s: bool(queue_of(s)) and queue_of(s)[0]["level"] == 2)
            self.assertEqual(rows(promoted), [(1, raised["code"], 2, "R2"), (2, priority["code"], 3, "R1"),
                                              (3, early["code"], 4, "R3")])

            self.visit(current["D01"], "finish", doctor="D01")
            updated = await_feed(monitor, lambda s: len(queue_of(s)) == 2)
            self.assertEqual(room(updated, "R1")["patient"], raised["code"])
            self.assertIn(room(updated, "R1")["stage"], {"heading_to_room", "at_room"})
            self.assertIsNone(room(updated, "R1")["consultation_seconds"])
            self.assertEqual(self.case_state(raised)["destination"], "R1")
            self.assertEqual(rows(updated), [(1, priority["code"], 3, "R2"), (2, early["code"], 4, "R1")])

            self.visit(current["D02"], "finish", "bed", doctor="D02")
            transfer = await_feed(monitor, lambda s: room(s, "R2")["stage"] == "bed_reserved")
            duration = room(transfer, "R2")["consultation_seconds"]
            self.assertEqual(room(transfer, "R2")["patient"], current["D02"]["code"])
            self.assertEqual(rows(transfer)[0][3], "R1")
            time.sleep(1.05)
            self.assertEqual(room(self.staff.state(), "R2")["consultation_seconds"], duration)
            task = self.assigned_transport(current["D02"])
            self.action(task, "accept")
            self.action(task, "pickup")
            moved = await_feed(monitor, lambda s: len(queue_of(s)) == 1)
            self.assertEqual(room(moved, "R2")["patient"], priority["code"])

    def test_clinic_forecast_shares_p_s_priority_and_preserves_er_eligibility(self):
        for doctor in ("D02", "D01", "D03"):
            _, case = self.register()
            self.triage(case)
            self.visit(case, "start", doctor=doctor)
        _, waiting_phone = self.register()
        self.triage(waiting_phone, 3)
        self.simulation("start", initial=12, interval=30, speed=2)

        def mixed(state):
            queues = state["clinic_schedule"]["queues"]
            return (any(row["patient_id"] == waiting_phone["id"] for row in queues["general"]) and
                    any(row["patient"].startswith("S") for row in queues["general"]) and bool(queues["er"]))

        self.wait_for_dashboard(mixed)
        self.simulation("pause")
        state = self.staff.state()
        self.assertTrue(mixed(state))
        schedule = state["clinic_schedule"]
        queues = schedule["queues"]
        people = {p["id"]: p for p in state["patients"]}
        sort = [(r["effective_priority"], -people[r["patient_id"]]["timing"]["general_wait_ms"], r["patient_id"])
                for r in queues["general"]]
        self.assertEqual(sort, sorted(sort))
        for kind, destinations in (("general", {"R1", "R2", "R3"}), ("er", {"ER01", "ER02"}), ("or", {"OR01"})):
            for row in queues[kind]:
                self.assertIn(row["projected_room"], destinations | {None})
                if kind == "er":
                    self.assertTrue(people[row["patient_id"]]["needs_er"])
        for room in schedule["rooms"]:
            rows = [row for queue in queues.values() for row in queue if row["projected_room"] == room["location"]]
            self.assertEqual(room["waiting_count"], len(rows))
            self.assertEqual(room["next_patient"], rows[0]["patient"] if rows else None)

    def test_general_aging_at_120_seconds_and_escalation_preserve_wait(self):
        self.resources(doctors=1, er=1)
        self.simulation("aging", aging_interval=60)
        self.presentation("reset_all", seed=42)
        self.presentation("exit")
        self.simulation("configure", interval=30, speed=4)
        self.simulation("arrivals", auto_arrivals=False)
        _, doctor_case = self.register()
        self.triage(doctor_case)
        self.visit(doctor_case, "start", doctor="D01")
        _, er_case = self.register()
        _, old = self.register()
        self.triage(old, 5)
        urgent_phone, urgent = self.register()
        self.triage(urgent, 3)
        aid = urgent_phone.send("/api/patient/help", {})
        self.action(aid, "accept")
        self.action(aid, "arrive")
        self.triage(er_case, 1)
        self.transfer(er_case, "ER01", "moving_er")
        _, fresh = self.register()
        available = next(n["id"] for n in self.staff.state()["staff"]
                         if n["kind"] == "nurse" and n["status"] == "available")
        fresh_triage = self.start_triage(fresh, available)

        def rows(kind="general"):
            return {row["patient_id"]: row for row in self.staff.state()["clinic_schedule"]["queues"][kind]}

        self.simulation("start")
        self.wait_for_dashboard(lambda s: s["simulation"]["clock_ms"] >= 80000, timeout=24)
        self.action(fresh_triage, "complete", level=3)
        initial = rows()
        self.assertEqual(initial[old["id"]]["effective_priority"], 4)
        self.assertLess(initial[fresh["id"]]["rank"], initial[old["id"]]["rank"])

        self.wait_for_dashboard(lambda s: s["simulation"]["clock_ms"] >= 120000, timeout=16)
        self.simulation("pause")
        frozen = rows()
        self.assertLess(frozen[old["id"]]["rank"], frozen[fresh["id"]]["rank"])
        self.assertEqual((frozen[old["id"]]["level"], frozen[old["id"]]["effective_priority"],
                          frozen[old["id"]]["aging_boost"]), (5, 3, 2))
        self.assertEqual((frozen[urgent["id"]]["level"], frozen[urgent["id"]]["effective_priority"]), (3, 3))
        time.sleep(.35)
        self.assertEqual(rows(), frozen)
        before = self.case_state(urgent)["timing"]
        self.assertGreaterEqual(before["total_general_wait_ms"], 120000)
        self.assertEqual(before["er_wait_ms"], 0)

        self.assertEqual(self.case_state(urgent)["level"], 3)
        self.action(aid, "complete", level=1)
        self.assertNotIn(urgent["id"], rows())
        self.assertEqual(rows("er")[urgent["id"]]["wait_seconds"], 0)
        state = self.case_state(urgent)
        self.assertEqual((state["status"], state["level"], state["surgery_urgency"]), ("bay_reserved", 1, 0))
        self.assertTrue(state["needs_stretcher"])
        self.assertFalse(state["needs_surgery"])
        self.assertEqual(state["timing"]["total_general_wait_ms"], before["total_general_wait_ms"])
        self.assertGreaterEqual(state["timing"]["confirmed_critical_at_ms"], state["timing"]["emergency_requested_at_ms"])
        self.assertEqual(urgent_phone.state("patient")["queue"]["kind"], "er")

        self.simulation("reset", initial=5, interval=30, speed=2, seed=42)
        self.assertEqual(self.case_state(urgent)["timing"], state["timing"])
        self.simulation("start")
        self.wait_for_dashboard(lambda s: s["simulation"]["clock_ms"] >= 1800)
        self.simulation("pause")
        self.assertGreaterEqual(self.case_state(urgent)["timing"]["er_wait_ms"], 1800)
        expected = next(row for row in rows().values() if row["hold"] is None)
        self.visit(doctor_case, "finish", doctor="D01")
        self.assertEqual(self.staff.state("staff", "D01")["room"]["patient_id"], expected["patient_id"])

    def test_er_strict_priority_uses_entry_time_and_reserves_on_release(self):
        self.resources(er=1)
        self.simulation("aging", aging_interval=1)
        self.addCleanup(self.simulation, "aging", aging_interval=60)
        _, occupant = self.register()
        self.triage(occupant, 1)
        self.transfer(occupant, "ER01", "moving_er")
        support = self.active_task(occupant, "support", "ER01")
        self.action(support, "accept")
        self.action(support, "arrive")
        self.visit(occupant, "start", doctor="D04")

        _, registered_first = self.register()
        _, level_two = self.register()
        _, critical_first = self.register()
        triage = self.start_triage(level_two)
        self.action(triage, "complete", level=2, needs_er=True)
        self.transfer(level_two, self.case_state(level_two)["destination"], "moving_bay")
        self.triage(critical_first, 1)
        self.triage(registered_first, 1)
        schedule = self.staff.state()["clinic_schedule"]
        self.assertTrue(schedule["er_shortage"])
        queue = schedule["queues"]["er"]
        self.assertEqual([row["patient_id"] for row in queue],
                         [critical_first["id"], registered_first["id"], level_two["id"]])
        self.assertGreaterEqual(queue[-1]["wait_seconds"], 1)
        self.assertTrue(all("effective_priority" not in row and "aging_boost" not in row for row in queue))
        self.assertEqual(self.case_state(occupant)["status"], "resuscitating")
        self.assertEqual(self.case_state(critical_first)["timing"]["total_general_wait_ms"], 0)

        support = self.active_task(critical_first, "triage")
        self.visit(occupant, "finish", doctor="D04")
        reserved = self.case_state(critical_first)
        self.assertEqual((reserved["status"], reserved["destination"]), ("er_reserved", "ER01"))
        self.assertEqual(self.case_state(registered_first)["status"], "bay_reserved")
        self.action(support, "complete", level=1, status=409)

    def test_surgery_urgency_precedes_entry_time_without_aging(self):
        self.simulation("aging", aging_interval=1)
        self.addCleanup(self.simulation, "aging", aging_interval=60)

        def rescue(doctor, bed):
            _, case = self.register()
            self.triage(case, 1)
            self.assertFalse(self.case_state(case)["needs_surgery"])
            self.transfer(case, bed, "moving_er")
            support = self.active_task(case, "support", bed)
            self.action(support, "accept")
            self.action(support, "arrive")
            self.visit(case, "start", doctor=doctor)
            return case

        in_or = rescue("D04", "ER01")
        self.visit(in_or, "finish", "surgery", doctor="D04")
        self.transfer(in_or, "OR01", "moving_or")
        support = self.active_task(in_or, "support", "OR01")
        self.action(support, "accept")
        self.action(support, "arrive")
        self.visit(in_or, "start", doctor="D06")

        slow = rescue("D04", "ER01")
        self.visit(slow, "finish", "surgery", doctor="D04", surgery_urgency=3)
        time.sleep(1.1)
        fast = rescue("D05", "ER02")
        self.visit(fast, "finish", "surgery", doctor="D05", surgery_urgency=1)
        queue = self.staff.state()["clinic_schedule"]["queues"]["or"]
        self.assertEqual([(row["patient_id"], row["surgery_urgency"]) for row in queue],
                         [(fast["id"], 1), (slow["id"], 3)])
        self.assertGreaterEqual(queue[1]["wait_seconds"], 1)
        self.assertTrue(all(row["resource_state"] == "occupied" and "aging_boost" not in row for row in queue))
        self.assertEqual(self.case_state(in_or)["status"], "surgery")
        self.assertIsNotNone(self.case_state(in_or)["timing"]["surgery_started_at_ms"])

        self.visit(in_or, "finish", "bed", doctor="D06")
        self.transfer(in_or, "B01", "moving_bed")
        self.assertEqual(self.case_state(fast)["destination"], "OR01")
        self.assertEqual(self.case_state(slow)["status"], "wait_or")
        self.transfer(fast, "OR01", "moving_or")
        same_urgency = rescue("D05", "ER02")
        self.visit(same_urgency, "finish", "surgery", doctor="D05", surgery_urgency=3)
        queue = self.staff.state()["clinic_schedule"]["queues"]["or"]
        self.assertEqual([row["patient_id"] for row in queue], [slow["id"], same_urgency["id"]])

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


    def simulation(self, action, **options):
        return self.staff.send("/api/demo/simulation", {"action": action, **options})

    def presentation(self, action, **options):
        state = self.staff.state()
        return self.staff.send("/api/demo/presentation", {
            "action": action, "stage": state["presentation"]["stage"],
            "scene": state["scene"], "instance": state["instance"], **options,
        })

    def reset_when_safe(self, **options):
        self.simulation("arrivals", auto_arrivals=False)
        deadline = time.monotonic() + 40
        while time.monotonic() < deadline:
            self.simulation("pause")
            result = self.staff.send("/api/demo/simulation", {"action": "reset", **options}, status=(200, 409))
            if "detail" not in result:
                return result
            self.assertIn("安全", result["detail"])
            self.simulation("start")
            time.sleep(.35)
        self.fail("Simulated clinical work did not reach a safe reset point")

    def wait_for_dashboard(self, test, timeout=16):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            snapshot = self.staff.state()
            if test(snapshot):
                return snapshot
            time.sleep(0.1)
        self.fail("Dashboard did not reach the expected state")

    def test_simulation_seed_and_reset_preserve_mobile_session(self):
        phone, real = self.register()
        real_task = phone.send("/api/patient/help", {})
        self.browser().send("/api/demo/simulation", {"action": "reset"}, status=401)
        self.staff.send("/api/demo/simulation", {"action": "reset", "initial": 4}, status=422)
        self.simulation("reset", seed=31415, initial=13, speed=4)

        def seeded_cases():
            return [(p["code"], p["level"], p["needs_bed"], p["ambulance"], (p["movement"] or {}).get("at"))
                    for p in self.staff.state()["patients"] if p["simulated"]]

        first = seeded_cases()
        self.assertEqual(len(first), 13)
        self.assertTrue(all(case[0].startswith("S") for case in first))
        self.simulation("reset", seed=31415, initial=13, speed=4)
        self.assertEqual(seeded_cases(), first)
        self.simulation("reset", seed=299, initial=13, speed=4)
        self.assertNotEqual(seeded_cases(), first)
        self.assertEqual(phone.state("patient")["patient"]["id"], real["id"])
        self.assertEqual(phone.state("patient")["task"]["id"], real_task["id"])

    def test_automatic_resuscitation_pause_and_speed(self):
        started = self.simulation("start", seed=17, initial=10, interval=2, speed=4)
        self.assertTrue(started["running"])
        self.assertEqual(started["spawned"], 10)
        self.simulation("event", event="ambulance")
        snapshot = self.wait_for_dashboard(
            lambda state: any(p["destination"] == "ER01" for p in state["patients"]))
        support = next(person for person in snapshot["staff"] if person["id"] == "D04")
        self.assertEqual(support["status"], "busy")
        self.assertEqual((support["movement"]["from"], support["movement"]["to"]), ("SUP", "ER01"))
        self.assertTrue(any(event["kind"] == "ambulance" for event in snapshot["events"]))
        self.simulation("configure", interval=3, speed=3)
        paused = self.simulation("pause")
        time.sleep(0.65)
        self.assertEqual(self.staff.state()["simulation"], paused)
        self.assertEqual((paused["interval"], paused["speed"]), (3, 3))
        self.simulation("start")
        snapshot = self.wait_for_dashboard(
            lambda state: state["statistics"]["completed"] > 0 and
            any(patient["status"] == "bed" for patient in state["patients"]))
        self.assertGreater(snapshot["simulation"]["spawned"], 11)
        self.assertGreater(snapshot["statistics"]["wait_count"], 0)

    def test_simulated_competition_preserves_phone_and_bell(self):
        self.simulation("reset", initial=12, speed=4)
        self.simulation("event", event="surge")
        snapshot = self.staff.state()
        reception = [t for t in snapshot["tasks"] if t.get("reception") and t["nurse"]]
        self.assertTrue(reception)
        self.assertEqual(snapshot["statistics"]["preempted"], 7)
        self.assertTrue(all(t["status"] == "assigned" for t in reception))
        self.assertTrue(any(t["status"] == "queued" and t["kind"] == "aid" for t in snapshot["tasks"]))
        self.assertEqual(len({t["nurse"] for t in snapshot["tasks"] if t["nurse"]}), 9)
        phone, _ = self.register()
        manual = phone.send("/api/patient/help", {})
        bell = self.staff.send("/api/demo/bell", {})
        self.assertEqual((manual["source"], manual["status"]), ("mobile", "queued"))
        self.assertEqual((bell["source"], bell["status"]), ("demo_bell", "queued"))
        for _ in range(7):
            current = {t["id"]: t for t in self.staff.state()["tasks"]}
            if all(current[request["id"]]["status"] == "assigned" for request in (manual, bell)):
                break
            task = next(t for t in current.values()
                        if t["source"] == "simulation" and t["kind"] == "aid" and t["status"] == "assigned")
            self.action(task, "accept")
            self.action(task, "arrive")
            self.action(task, "complete")
        else:
            self.fail("Phone and bell requests did not get a nurse after simulated work was completed")
        current = {t["id"]: t for t in self.staff.state()["tasks"]}
        manual, bell = current[manual["id"]], current[bell["id"]]
        self.action(manual, "accept")
        self.action(bell, "accept")
        simulated = next(t for t in self.staff.state()["tasks"]
                         if t["source"] == "simulation" and t["kind"] == "aid" and t["status"] == "assigned")
        staff_phone = self.browser()
        staff_phone.login()
        taken = self.action(simulated, "accept", client=staff_phone)
        self.assertTrue(taken["manual"])
        self.simulation("start")
        self.wait_for_dashboard(lambda state: state["simulation"]["clock_ms"] > state["walk_ms"] + 4500)
        tasks = {t["id"]: t for t in self.staff.state()["tasks"]}
        for task in (manual, bell, simulated):
            self.assertEqual(tasks[task["id"]]["status"], "en_route")
        self.action(simulated, "arrive", client=staff_phone)
        self.action(simulated, "complete", client=staff_phone)

    def test_phone_and_system_patients_share_automatic_workflow(self):
        phone, before = self.register()
        self.assertFalse(before["auto_managed"])
        self.simulation("start", initial=10, interval=30, speed=4)
        later_phone, later = self.register()
        self.assertTrue(later["auto_managed"])
        aid = later_phone.send("/api/patient/help", {})
        self.assertEqual((aid["source"], aid["patient"], aid["priority"], aid["auto_managed"]),
                         ("mobile", later["code"], 1, True))
        self.assertEqual(later_phone.send("/api/patient/help", {})["id"], aid["id"])
        seen, aid_stages = set(), set()
        mixed_nursing = mixed_rooms = False
        end = time.monotonic() + 32
        while time.monotonic() < end:
            state = self.staff.state()
            people = {p["id"]: p for p in state["patients"]}
            p = people[before["id"]]
            self.assertEqual(p["code"], "P07")
            self.assertFalse(p["simulated"])
            self.assertTrue(p["auto_managed"])
            self.assertEqual(state["attendance"]["phone_registered"], 2)
            self.assertGreaterEqual(state["attendance"]["system_generated"], 10)
            seen.add(p["status"])
            nursing = {t["patient"][0] for t in state["tasks"] if t["nurse"] and t["auto_managed"] and t["patient"]}
            mixed_nursing |= nursing == {"P", "S"}
            rooms = {people[r["patient_id"]]["code"][0] for r in state["rooms"] if r["patient_id"]}
            mixed_rooms |= rooms == {"P", "S"}
            self.assertEqual(len([t for t in state["trolleys"] if t["task_id"]]),
                             len({t["task_id"] for t in state["trolleys"] if t["task_id"]}))
            task = next((t for t in [*state["tasks"], *state["history"]] if t["id"] == aid["id"]), None)
            if task:
                aid_stages.add(task["status"])
                if task["status"] in {"en_route", "arrived", "done"}:
                    self.assertTrue(task["route_simulated"])
            if p["status"] == "discharged":
                break
            time.sleep(.06)
        self.assertTrue({"triaging", "called", "consulting", "bed_reserved", "moving_bed", "bed", "discharged"} <= seen,
                        seen)
        self.assertTrue({"en_route", "arrived", "done"} <= aid_stages, aid_stages)
        self.assertTrue(mixed_nursing and mixed_rooms)
        self.assertEqual(phone.state("patient")["patient"]["status"], "discharged")

    def test_paused_phone_aid_survives_scene_reset_and_resumes(self):
        phone, patient = self.register()
        aid = phone.send("/api/patient/help", {})
        self.assertFalse(aid["auto_managed"])
        self.simulation("start", initial=10, interval=30)
        self.wait_for_dashboard(lambda state: any(t["id"] == aid["id"] and t["status"] == "en_route"
                                                for t in state["tasks"]))
        pause = self.simulation("pause")

        def current_aid():
            return phone.state("patient")["task"]

        frozen = current_aid()
        self.assertEqual(frozen["status"], "en_route")
        time.sleep(.55)
        self.assertEqual(current_aid(), frozen)
        self.assertEqual(self.staff.state()["simulation"]["clock_ms"], pause["clock_ms"])
        self.simulation("reset", initial=12, interval=30, speed=2, seed=77)
        new = current_aid()
        self.assertEqual((new["id"], new["lease"], new["status"]), (aid["id"], frozen["lease"], "en_route"))
        self.assertEqual(new["route_at"], frozen["route_at"] - pause["clock_ms"])
        self.assertEqual(phone.state("patient")["patient"]["id"], patient["id"])
        self.assertEqual(self.staff.state()["attendance"], {"phone_registered": 1, "system_generated": 12})
        self.simulation("start")
        self.wait_for_dashboard(lambda state: any(t["id"] == aid["id"] and t["status"] == "done"
                                                for t in state["history"]))

    def test_reset_all_preserves_a_real_phone_patients_loaded_trolley_and_bed(self):
        phone, patient = self.prepare_bed()
        task = self.assigned_transport(patient)
        self.action(task, "accept")
        self.action(task, "pickup")
        self.presentation("select", value=1)
        self.addCleanup(self.presentation, "exit")
        self.presentation("initialize")
        self.presentation("reset_all")

        state = self.staff.state()
        live = next(t for t in state["tasks"] if t["id"] == task["id"])
        for key in ("id", "lease", "nurse", "trolley", "destination"):
            self.assertEqual(live[key], task[key])
        self.assertEqual(live["status"], "picked_up")
        self.assertTrue(any(t["id"] == live["trolley"] and t["task_id"] == live["id"] for t in state["trolleys"]))
        bed = next(b for b in state["beds"] if b["location"] == live["destination"])
        self.assertEqual((bed["status"], bed["patient_id"]), ("reserved", patient["id"]))
        self.assertEqual(phone.state("patient")["patient"]["id"], patient["id"])
        self.action(live, "deliver")
        self.assertEqual(self.case_state(patient)["status"], "bed")

    def test_staff_takeover_freezes_auto_work_but_allows_manual_actions(self):
        self.simulation("start", initial=10, interval=30)
        phone, case = self.register()
        aid = phone.send("/api/patient/help", {})
        moving_state = self.wait_for_dashboard(lambda state: any(
            t["id"] == aid["id"] and t["status"] == "en_route" for t in state["tasks"]))
        moving = next(t for t in moving_state["tasks"] if t["id"] == aid["id"])
        self.simulation("pause")
        second_phone = self.browser()
        second_phone.login()
        wrong = "N02" if moving["nurse"] != "N02" else "N01"
        self.action(moving, "takeover", role=wrong, client=second_phone, status=409)
        taken = self.action(moving, "takeover", client=second_phone)
        self.assertEqual((taken["status"], taken["auto_managed"], taken["route_simulated"], taken["manual"]),
                         ("en_route", False, False, True))
        self.action(moving, "takeover", status=409)
        self.action(moving, "arrive")
        self.action(moving, "complete", client=second_phone)
        self.assertEqual(phone.state("patient")["task"]["status"], "done")
        self.assertTrue(self.case_state(case)["auto_managed"])

        before = self.simulation("start")["clock_ms"]
        state = self.wait_for_dashboard(lambda state: any(
            p["id"] == case["id"] and p["status"] in {"called", "consulting"} for p in state["patients"]))
        doctor = next(r["doctor"] for r in state["rooms"] if r["patient_id"] == case["id"])
        owned = self.visit(case, "takeover", doctor=doctor)
        self.assertFalse(owned["auto_managed"])
        self.simulation("configure", interval=30, speed=4)
        self.wait_for_dashboard(lambda state: state["simulation"]["clock_ms"] > before + 16000)
        self.assertEqual(self.case_state(case)["status"], owned["status"])

    def test_simulated_timeout_and_bed_pressure(self):
        self.configure_care(round_interval=180, abnormal_rate=0, observation_min=120, observation_max=120)
        self.addCleanup(self.configure_care)
        self.simulation("reset", initial=15, interval=3, speed=4)
        self.simulation("event", event="timeout")
        original = next(t for t in self.staff.state()["tasks"] if t["source"] == "simulation" and t["kind"] == "aid")
        self.simulation("event", event="beds")
        self.simulation("start")
        snapshot = self.wait_for_dashboard(lambda state: state["statistics"]["reassigned"] > 0)
        assigned = next(t for t in snapshot["tasks"] if t["id"] == original["id"])
        self.assertNotEqual((assigned["nurse"], assigned["lease"]), (original["nurse"], original["lease"]))
        self.assertTrue(any(event["kind"] == "timeout" for event in snapshot["events"]))
        def candidate(state):
            people = {p["id"]: p for p in state["patients"]}
            available_doctors = {m["id"] for m in state["staff"] if m["kind"] != "nurse" and
                                 m["duty"] in {"idle", "called", "wait_bed", "bed_reserved", "wait_recovery"}}
            pending_aid = {t["patient_id"] for t in state["tasks"] if t["kind"] in {"aid", "site"}}
            return next(((i, p) for i, b in enumerate(state["beds"])
                         if b["status"] == "occupied" and (p := people[b["patient_id"]])["status"] in {"bed", "recovery"}
                         and p["condition_status"] == "stable" and not p["follow_up"] and p["id"] not in pending_aid
                         and p["primary_doctor_id"] in available_doctors), None)

        def full_with_waiter(state):
            return (all(bed["patient_id"] for bed in state["beds"]) and
                    any(p["status"] == "wait_bed" and not p["emergency_state"] for p in state["patients"]))

        for attempt in range(3):
            self.wait_for_dashboard(lambda s: full_with_waiter(s) and candidate(s), timeout=35)
            self.simulation("pause")
            snapshot = self.staff.state()
            dischargeable = candidate(snapshot)
            if full_with_waiter(snapshot) and dischargeable:
                break
            if attempt < 2:
                self.simulation("start")
        else:
            self.fail("Did not reach a full ward with an eligible discharge")
        index, case = dischargeable
        blocked = {t["patient_id"] for t in snapshot["tasks"] if t["kind"] in {"aid", "site"} or
                   (t["kind"] == "transport" and t["status"] != "returning")}
        waiting = [p for p in snapshot["patients"] if p["status"] in {"wait_bed", "wait_recovery"} and
                   p["id"] not in blocked]
        self.assertTrue(waiting)
        expected = min(waiting, key=lambda p: p["bed_order"])
        self.staff.send(f"/api/staff/bed/{case['id']}/release", {"role": case["primary_doctor_id"]})
        self.assertEqual(self.staff.state()["beds"][index]["patient_id"], expected["id"])


if __name__ == "__main__":
    unittest.main()
