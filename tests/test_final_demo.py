"""Verify the public demo lifecycle through the real scheduler and FastAPI."""
import json
import os
import tempfile
import unittest
from urllib.error import HTTPError
from urllib.request import Request
from unittest.mock import patch

from test_buzzer import wait_tones
from test_presentation import Client, advance, dashboard, key, register, services


def act(client, action, value=0, *, confirm=False, event="none"):
    state = dashboard(client)
    return client.http("/api/demo/presentation", {
        "action": action, "stage": state["presentation"]["stage"], "value": value,
        "instance": state["instance"], "scene": state["scene"], "seed": 43,
        "confirm": confirm, "event": event,
    })


class FinalDemoTest(unittest.TestCase):
    def test_all_nine_prepare_and_replay_without_accumulating_cases(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            self.assertEqual(dashboard(client)["simulation"]["aging_interval"], 15)
            previous = set()
            for stage in range(1, 10):
                with self.subTest(stage=stage):
                    act(client, "prepare", stage)
                    ready = dashboard(client)
                    self.assertTrue(ready["presentation"]["ready"], ready["presentation"])
                    self.assertFalse(ready["simulation"]["running"])
                    self.assertTrue(ready["simulation"]["auto_arrivals"])
                    self.assertEqual(ready["simulation"]["aging_interval"], 15)
                    self.assertEqual(ready["presentation"]["stage"], stage)
                    self.assertNotIn("reaper_monitor", ready)
                    self.assertFalse(previous & {p["id"] for p in ready["patients"]})
                    self.check_resources(ready)
                    self.check_conditions(stage, ready)
                    act(client, "replay")
                    replay = dashboard(client)
                    self.assertTrue(replay["presentation"]["ready"])
                    self.assertNotEqual(replay["instance"], ready["instance"])
                    self.assertEqual(replay["simulation"]["clock_ms"], ready["simulation"]["clock_ms"])
                    state = lambda s: [(p["code"], p["level"], p["status"], p["location"]) for p in s["patients"]]
                    self.assertEqual(state(ready), state(replay))
                    previous = {p["id"] for p in replay["patients"]}

    def check_resources(self, state):
        owned_nurses = [t["nurse"] for t in state["tasks"] if t["nurse"]]
        owned_carts = [t["trolley"] for t in state["tasks"] if t.get("trolley")]
        self.assertEqual(len(owned_nurses), len(set(owned_nurses)))
        self.assertEqual(len(owned_carts), len(set(owned_carts)))

    def check_conditions(self, stage, state):
        statuses = [p["status"] for p in state["patients"]]
        if stage == 1:
            self.assertGreaterEqual(statuses.count("triage"), 2)
            self.assertGreaterEqual(statuses.count("waiting"), 2)
            self.assertIn("consulting", statuses)
            self.assertIn("bed", statuses)
        if stage in {2, 3}:
            self.assertEqual(statuses.count("consulting"), state["capacity"]["doctors"])
            self.assertGreaterEqual(len(state["clinic_schedule"]["queues"]["general"]), 2)
        if stage == 4:
            self.assertEqual(len([t for t in state["tasks"] if t["nurse"]]), state["capacity"]["nurses"])
        if stage == 6:
            self.assertEqual(statuses.count("resuscitating"), state["capacity"]["er"])
            self.assertIn("wait_er", statuses)
            self.assertEqual(state["congestion"]["state"], "RED")
        if stage == 7:
            self.assertIn("bed", statuses)
            self.assertIn("round", {t["kind"] for t in state["tasks"]})
        if stage == 8:
            self.assertEqual(state["congestion"]["state"], "GREEN")

    def test_aging_exact_boundaries_and_shorter_interval_stays_configured(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            act(client, "prepare", 3)
            act(client, "arrivals", 0)
            act(client, "run")
            observed = set()
            for _ in range(145):
                raw = client.core("EXPERIMENT", "step", 1)
                queue = raw["clinic_schedule"]["queues"]["general"]
                low = next(p for p in queue if p["level"] == 5)
                self.assertIsNone(low["hold"])
                self.assertEqual(low["effective_priority"], max(3, 5 - low["wait_seconds"] // 15))
                observed.add((low["wait_seconds"], low["effective_priority"]))
                level2 = next(p for p in queue if p["level"] == 2)
                level3 = next(p for p in queue if p["level"] == 3)
                self.assertLess(level2["rank"], low["rank"])
                if low["effective_priority"] == 3:
                    self.assertLess(low["rank"], level3["rank"])
            self.assertTrue({(14, 5), (15, 4), (29, 4), (30, 3)} <= observed)
            client.http("/api/demo/simulation", {"action": "aging", "aging_interval": 9})
            act(client, "replay", confirm=True)
            self.assertTrue(dashboard(client)["presentation"]["ready"])
            act(client, "prepare", 5)
            self.assertEqual(dashboard(client)["simulation"]["aging_interval"], 9)
            act(client, "speed", 2)
            key(client, "#")
            self.assertEqual(dashboard(client)["simulation"]["speed"], 4)
            key(client, "*")
            self.assertEqual(dashboard(client)["simulation"]["speed"], 2)

    def test_priority_focus_is_the_scheduler_first_call(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            act(client, "prepare", 2)
            first = dashboard(client)["clinic_schedule"]["queues"]["general"][0]
            act(client, "arrivals", 0)
            act(client, "run")
            state = advance(client, 140, lambda s: s["presentation"]["result"]["patient_id"] == first["patient_id"])
            selected = state["presentation"]["result"]
            self.assertEqual(selected["patient_id"], first["patient_id"])
            self.assertEqual(selected["effective_priority"], first["effective_priority"])
            self.assertGreater(selected["wait_ms"], first["wait_seconds"] * 1000)
            self.assertIn(selected["patient_stage"], {"called", "consulting"})

    def test_preemption_and_background_care_after_start(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            act(client, "prepare", 4)
            act(client, "run")
            active = advance(client, 12)
            phone, patient = register(client)
            self.assertTrue(any(t["kind"] == "escort" and t["status"] in {"en_route", "arrived"}
                                for t in active["tasks"]))
            aid = phone.http("/api/patient/help", {})
            self.assertEqual(aid["patient_id"], patient["id"])
            self.assertTrue(aid["preempted_task"])
            original = next(t for t in dashboard(client)["tasks"] if t["id"] == aid["preempted_task"])
            self.assertEqual(original["status"], "suspended")
            resumed = advance(client, 32, lambda s: s["performance"]["resumed"] > 0)
            self.assertEqual(resumed["performance"]["resumed"], 1)
            self.assertTrue(any(t["id"] == original["id"] and t["status"] != "suspended" for t in resumed["tasks"]))
            self.assertGreater(resumed["simulation"]["spawned"], active["simulation"]["spawned"])
            self.check_resources(dashboard(client))

    def test_soft_reset_fences_stale_requests_and_preserves_services(self):
        with patch.dict(os.environ, ER_BUZZER_MODE="mock"), tempfile.TemporaryFile() as log:
            with services(log, experiment=True, led_mode="mock") as client:
                guest = Client(client.url.rsplit(":", 1)[-1], None, None)
                with self.assertRaises(HTTPError) as unauthorized:
                    act(guest, "system_reset", confirm=True)
                self.assertEqual(unauthorized.exception.code, 401)
                client.http("/api/demo/resources", dict(nurses=5, doctors=2, er=1, triage=1, beds=4, trolleys=2))
                client.http("/api/demo/simulation", {"action": "aging", "aging_interval": 9})
                act(client, "prepare", 9)
                old = dashboard(client)
                key(client, "1")
                self.assertTrue(dashboard(client)["reaper_revealed"])
                phone, patient = register(client)
                aid = phone.http("/api/patient/help", {})
                self.assertEqual(wait_tones(log, 1)[0][:3], ("ON", "sos", aid["id"]))
                with self.assertRaises(HTTPError) as unconfirmed:
                    act(client, "prepare", 1)
                self.assertEqual(unconfirmed.exception.code, 409)
                with self.assertRaises(HTTPError) as refused:
                    act(client, "system_reset")
                self.assertEqual(refused.exception.code, 409)
                act(client, "system_reset", confirm=True)
                cleared = dashboard(client)
                self.assertEqual(wait_tones(log, 2)[-1][:2], ("OFF", "sos"))
                self.assertFalse(cleared["simulation"]["configured"])
                self.assertEqual(cleared["simulation"]["aging_interval"], 15)
                self.assertEqual(cleared["performance"]["visits_done"], 0)
                self.assertEqual(cleared["statistics"]["response_count"], 0)
                self.assertEqual(tuple(cleared["capacity"].values()), (9, 3, 2, 2, 10, 10))
                self.assertEqual(cleared["congestion"]["state"], "GREEN")
                self.assertNotEqual(cleared["instance"], old["instance"])
                self.assertEqual(cleared["presentation"]["stage"], 0)
                self.assertFalse(cleared["events"])
                for collection in ("patients", "tasks", "history", "emergencies", "observation_queue"):
                    self.assertFalse(cleared[collection], collection)
                self.assertTrue(all(x["status"] == "available" for x in cleared["beds"] + cleared["trolleys"]))
                self.assertNotIn("reaper_monitor", cleared)
                self.assertTrue(cleared["authenticated"])
                self.assertIsNone(phone.http("/api/state/patient")["patient"])
                stale = Request(phone.url + "/api/patient/register", data=json.dumps(
                    {"location": "A", "symptoms": "延遲掛號"}).encode(),
                    headers={"Content-Type": "application/json", "X-ER-Instance": old["instance"]})
                with self.assertRaises(HTTPError) as denied:
                    phone.opener.open(stale, timeout=5)
                self.assertEqual(denied.exception.code, 409)
                body = dict(role=aid["nurse"], lease=aid["lease"], action="accept", instance=old["instance"])
                with self.assertRaises(HTTPError) as previous:
                    client.http(f"/api/staff/task/{aid['id']}", body)
                self.assertEqual(previous.exception.code, 409)
                new = phone.http("/api/patient/register", {"location": "A", "symptoms": "重新掛號"})
                self.assertGreater(new["id"], patient["id"])
                replacement = phone.http("/api/patient/help", {})
                self.assertGreater(replacement["id"], aid["id"])
                self.assertGreater(replacement["lease"], aid["lease"])
                act(client, "prepare", 6, confirm=True)
                self.assertEqual(dashboard(client)["congestion"]["state"], "RED")
                act(client, "system_reset", confirm=True)
                self.assertEqual(dashboard(client)["congestion"]["state"], "GREEN")

    def test_ambulance_and_er_reallocation_run_through_normal_tasks(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            act(client, "prepare", 5)
            act(client, "arrivals", 0)
            act(client, "run")
            key(client, "B")
            arrival = next(p for p in dashboard(client)["patients"] if p["ambulance"])
            self.assertEqual(arrival["location"], "AMB")
            self.assertFalse(arrival["ambulance_triaged"])
            treated = advance(client, 65, lambda s: any(
                p["id"] == arrival["id"] and p["status"] == "resuscitating" for p in s["patients"]))
            admitted = next(p for p in treated["patients"] if p["id"] == arrival["id"])
            self.assertTrue(admitted["ambulance_triaged"])
            self.assertIn(admitted["location"], {"ER01", "ER02"})
            self.assertEqual(admitted["status"], "resuscitating")
            act(client, "prepare", 6, confirm=True)
            state = dashboard(client)
            waiting = next(p for p in state["patients"] if p["status"] == "wait_er")
            self.assertEqual(state["congestion"]["state"], "RED")
            act(client, "run")
            next_case = advance(client, 120, lambda s: any(
                p["id"] == waiting["id"] and p["status"] == "resuscitating" for p in s["patients"]))
            self.assertTrue(any(p["id"] == waiting["id"] and p["status"] == "resuscitating" for p in next_case["patients"]))
            self.check_resources(dashboard(client))
