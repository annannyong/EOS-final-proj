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
            self.assertTrue(any(p["status"] == "wait_er" and p["location"].startswith("W") and p["trolley"]
                                for p in state["patients"]))
            self.assertEqual(state["congestion"]["state"], "RED")
        if stage == 7:
            self.assertEqual(statuses.count("bed"), 4)
            self.assertTrue(any(t["kind"] == "round" and t["status"] == "arrived" for t in state["tasks"]))
        if stage == 8:
            self.assertEqual(state["congestion"]["state"], "GREEN")

    def test_ward_prepares_staggered_rounds_and_assesses_the_selected_patient(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            act(client, "prepare", 7)
            ready = dashboard(client)
            ward = [p for p in ready["patients"] if p["status"] == "bed"]
            self.assertEqual(len(ward), 4)
            self.assertEqual(len({p["location"] for p in ward}), 4)
            self.assertTrue(all(p["primary_doctor_id"] and p["observation"]["active"] for p in ward))
            times = sorted(p["observation"]["next_round_in_ms"] for p in ward)
            self.assertEqual([b - a for a, b in zip(times, times[1:])], [5000] * 3)
            self.assertTrue(any(t["kind"] == "round" and t["status"] == "arrived" and t["nurse"] == "N09"
                                for t in ready["tasks"]))
            self.assertTrue(any(p["status"] == "consulting" for p in ready["patients"]))
            target = next(p for p in ward if p["id"] == ready["presentation"]["result"]["patient_id"])
            self.assertEqual(target["condition_status"], "stable")
            act(client, "run")
            key(client, "D")
            reported = dashboard(client)
            task = next(t for t in reported["tasks"] if t["source"] == "controller" and t["kind"] == "aid")
            self.assertEqual((task["patient_id"], task["priority"]), (target["id"], 1))
            case = next(p for p in reported["patients"] if p["id"] == target["id"])
            self.assertEqual(case["level"], target["level"])
            self.assertIsNone(case["follow_up"])
            self.assertIn(("doctor_notified", target["primary_doctor_id"]),
                          [(e["event"], e["actor"]) for e in case["observation_events"]])
            doctor = client.http(f"/api/state/staff?role={target['primary_doctor_id']}")
            self.assertTrue(any(target["code"] in e["message"] and "病況異常通知" in e["message"]
                                for e in doctor["alerts"]))
            with self.assertRaises(HTTPError) as duplicate:
                act(client, "incident", ward[0]["id"], event="crisis")
            self.assertEqual(duplicate.exception.code, 409)
            act(client, "pause")
            act(client, "speed", 2)
            frozen = dashboard(client)
            self.assertEqual(frozen["simulation"]["clock_ms"], ready["simulation"]["clock_ms"])
            self.assertEqual(frozen["simulation"]["speed"], 2)
            act(client, "run")
            treated = advance(client, 60, lambda s: any(
                p["id"] == target["id"] and p["status"] == "resuscitating" for p in s["patients"]))
            case = next(p for p in treated["patients"] if p["id"] == target["id"])
            self.assertEqual((case["level"], case["status"]), (1, "resuscitating"))
            self.assertTrue(case["needs_stretcher"])
            self.assertNotEqual(treated["congestion"]["state"], "RED")
            self.assertIn(target["id"], [p["patient_id"] for p in treated["critical_cases"]])
            self.assertTrue(any(t["kind"] == "transport" and t["location"] == target["location"] and
                                t["patient_id"] == target["id"] for t in treated["tasks"]))
            other_ids = {p["id"] for p in ward} - {target["id"]}
            later = advance(client, 25, lambda s: all(p["observation"]["last_round_at_ms"] for p in s["patients"]
                                                     if p["id"] in other_ids))
            for patient in ward:
                if patient == target:
                    continue
                current = next(p for p in later["patients"] if p["id"] == patient["id"])
                self.assertGreater(current["observation"]["last_round_at_ms"], 0)
            self.check_resources(dashboard(client))
            act(client, "system_reset", confirm=True)
            self.assertFalse(dashboard(client)["critical_cases"])

    def test_ward_prepares_to_actual_enabled_bed_count_and_uses_dashboard_target(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            client.http("/api/demo/resources", dict(nurses=9, doctors=3, er=2, triage=2, beds=2, trolleys=10))
            act(client, "prepare", 7)
            ready = dashboard(client)
            self.assertTrue(ready["presentation"]["ready"])
            ward = [p for p in ready["patients"] if p["status"] == "bed"]
            self.assertEqual(len(ward), 2)
            act(client, "run")
            act(client, "incident", ward[0]["id"], event="crisis")
            active = dashboard(client)
            task = next(t for t in active["tasks"] if t["kind"] == "aid" and t["source"] == "dashboard")
            self.assertEqual(task["patient_id"], ready["presentation"]["result"]["patient_id"])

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

    def test_return_parking_rescue_and_recovery(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            for delay in (0, 2, 3):
                with self.subTest(delay=delay):
                    act(client, "prepare", 4, confirm=True)
                    ready = dashboard(client)
                    self.assertTrue(ready["presentation"]["ready"])
                    self.check_resources(ready)
                    self.assertFalse(any(n["status"] == "available" for n in ready["staff"] if n["kind"] == "nurse"))
                    self.assertTrue(any(p["location"] == "A" and p["status"] == "waiting" for p in ready["patients"]))
                    old = next(t for t in ready["tasks"] if t["status"] == "returning")
                    act(client, "run")
                    if delay:
                        advance(client, delay)
                    if delay == 2:
                        phone, _ = register(client)
                        aid = phone.http("/api/patient/help", {})
                    else:
                        act(client, "incident", event="bell")
                        aid = next(t for t in dashboard(client)["tasks"] if t["kind"] == "site")
                    self.assertEqual(aid["preempted_task"], old["id"])
                    state = client.core("STATE")
                    stages = []
                    for _ in range(180):
                        tasks = {t["id"]: t for t in state["tasks"]}
                        original, emergency = tasks[old["id"]], tasks[aid["id"]]
                        status = original["status"]
                        if not stages or stages[-1] != status:
                            stages.append(status)
                        cart = next(c for c in state["trolleys"] if c["id"] == old["trolley"])
                        self.check_resources(dict(tasks=[t for t in tasks.values() if t["status"] != "done"]))
                        if status == "done":
                            self.assertNotEqual(cart["task_id"], old["id"])
                            break
                        self.assertEqual(cart["task_id"], old["id"])
                        if status == "parking_cart":
                            self.assertEqual(original["nurse"], old["nurse"])
                            self.assertEqual(original["suspended_from"], "returning")
                            bay = next(b for b in state["corridor_bays"] if b["location"] == original["park_destination"])
                            self.assertEqual(original["parking_path"][-1], bay["point"])
                        if status == "suspended":
                            self.assertEqual(cart["location"], bay["location"])
                            self.assertEqual(original["interrupted_by"], emergency["id"])
                            self.assertEqual(emergency["nurse"], old["nurse"])
                        if status == "resuming":
                            self.assertEqual(emergency["status"], "done")
                            self.assertEqual(original["cart_origin"], bay["location"])
                        state = client.core("EXPERIMENT", "step", 1)
                    self.assertEqual(stages, ["parking_cart", "suspended", "resuming", "en_route", "returning", "done"])
                    self.assertGreater(state["simulation"]["spawned"], ready["simulation"]["spawned"])

    def test_direct_ambulance_transfer_and_manual_handoff(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            for manual in (False, True):
                act(client, "prepare", 5, confirm=True)
                act(client, "run")
                key(client, "B")
                state = advance(client, 45, lambda s: any(t.get("phase") == "ambulance_triage" for t in s["tasks"]))
                reception = next(t for t in state["tasks"] if t.get("phase") == "ambulance_triage")

                def action(task, step):
                    return client.http(f"/api/staff/task/{task['id']}", dict(instance=state["instance"],
                                       role=task["nurse"], lease=task["lease"], action=step, level=1))

                if manual:
                    action(reception, "takeover")
                    advance(client, 2)
                    action(reception, "complete")
                else:
                    advance(client, 2)
                state = dashboard(client)
                self.check_resources(state)
                transfer = next(t for t in state["tasks"] if t["patient_id"] == reception["patient_id"]
                                and t["kind"] == "transport")
                self.assertEqual(transfer["nurse"], reception["nurse"])
                self.assertEqual(transfer["trolley"], reception["trolley"])
                self.assertTrue(transfer["reuse_trolley"])
                crew = next(n for n in state["staff"] if n["id"] == reception["nurse"])
                self.assertIsNone(crew["return_movement"])
                if manual:
                    self.assertEqual(crew["location"], "AMB")
                    self.assertEqual(transfer["status"], "assigned")
                    transfer = action(transfer, "accept")
                    self.assertTrue(transfer["pickup_ready"])
                    transfer = action(transfer, "pickup")
                self.assertEqual(transfer["status"], "picked_up")
                self.assertFalse(transfer["from_return"])
                self.assertEqual(transfer["origin"], "AMB")
                self.assertEqual(transfer["empty_leg_ms"], 0)

    def test_full_er_reuses_ambulance_cart_in_waiting_bay_and_directly_into_er(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            act(client, "prepare", 6)
            act(client, "run")
            key(client, "B")
            case = next(p for p in dashboard(client)["patients"] if p["ambulance"])
            cart = None
            phases = set()
            approaches = {}
            for _ in range(115):
                state = advance(client, 1)
                p = next(p for p in state["patients"] if p["id"] == case["id"])
                active = [t for t in state["tasks"] if t["status"] != "done"]
                self.check_resources(dict(tasks=active))
                task = next((t for t in active if t["kind"] == "transport" and t["patient_id"] == p["id"]), None)
                if task and task["reception"]:
                    cart = task["trolley"]
                if not p["ambulance_triaged"]:
                    continue
                self.assertIsNotNone(cart)
                self.assertTrue(p["needs_stretcher"])
                if p["location"].startswith("ER"):
                    self.assertEqual(phases, {"moving_bay", "wait_er", "moving_er"})
                    break
                self.assertEqual(p["trolley"], cart)
                resource = next(c for c in state["trolleys"] if c["id"] == cart)
                self.assertEqual(resource["patient_id"], p["id"])
                if p["status"] == "wait_er" and p["location"].startswith("W"):
                    self.assertEqual(resource["location"], p["location"])
                    self.assertTrue(any(row["patient_id"] == p["id"] for row in state["clinic_schedule"]["queues"]["er"]))
                    phases.add("wait_er")
                if not task:
                    continue
                self.assertEqual(task["trolley"], cart)
                self.assertTrue(task["reuse_trolley"])
                self.assertEqual(resource["task_id"], task["id"])
                self.assertEqual(task["empty_leg_ms"], 0)
                if task["status"] == "en_route":
                    approaches[task["id"]] = task
                if task["status"] == "picked_up":
                    phases.add(p["status"])
                    approach = approaches.get(task["id"])
                    if approach:
                        self.assertEqual(task["lease"], approach["lease"])
                        self.assertGreaterEqual(task["arrival_at"] - approach["route_at"], approach["approach_ms"])
            else:
                self.fail("ER never received the waiting ambulance transfer")
