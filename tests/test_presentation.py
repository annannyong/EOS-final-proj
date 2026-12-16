"""Exercise the presentation and load model through the real Core and FastAPI."""
import os
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from urllib.error import HTTPError
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "exp"))
from common.services import Client, services


def dashboard(client):
    return client.http("/api/state/dashboard")


def control(client, action, value=0, event="none"):
    state = dashboard(client)
    return client.http("/api/demo/presentation",
                       dict(action=action, stage=state["presentation"]["stage"], scene=state["scene"],
                            instance=state["instance"], value=value, event=event, seed=43))


def key(client, value, source="pc"):
    state = dashboard(client)
    return client.http("/api/demo/controller",
                       dict(key=value, action="press", source=source, client="1" * 32,
                            scene=state["scene"], instance=state["instance"]))


def advance(client, seconds, predicate=None):
    for _ in range(seconds):
        state = client.core("EXPERIMENT", "step", 4)
        if predicate and predicate(state):
            break
    return state


def register(client, symptoms="演示掛號"):
    phone = Client(client.url.rsplit(":", 1)[-1], None, None)
    phone.http("/api/state/patient")
    return phone, phone.http("/api/patient/register", dict(location="A", symptoms=symptoms))


class PresentationTest(unittest.TestCase):
    def test_independent_initialization_and_background_activity(self):
        for stage in range(1, 9):
            with self.subTest(stage=stage), tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
                control(client, "select", stage)
                control(client, "initialize")
                prepared = dashboard(client)
                self.assertEqual(prepared["presentation"]["stage"], stage)
                self.assertTrue(prepared["presentation"]["initialized"])
                self.assertFalse(prepared["simulation"]["running"])
                self.assertTrue(prepared["simulation"]["auto_arrivals"])
                self.assertEqual(prepared["simulation"]["speed"], 1)
                self.assertEqual(tuple(prepared["capacity"].values()), (9, 3, 2, 2, 10, 10))
                ids = {p["id"] for p in prepared["patients"]}
                control(client, "reset_scenario")
                reset = dashboard(client)
                self.assertFalse(ids & {p["id"] for p in reset["patients"]})
                phone, patient = register(client)
                aid = phone.http("/api/patient/help", {})
                control(client, "continue")
                running = advance(client, 26)
                self.assertGreater(running["simulation"]["spawned"], reset["simulation"]["spawned"])
                self.assertTrue(any(t["kind"] == "triage" for t in running["tasks"]))
                self.assertEqual(phone.http("/api/state/patient")["patient"]["id"], patient["id"])
                self.assertTrue(any(t["id"] == aid["id"] for t in running["tasks"]))

    def test_selection_and_reset_keep_real_cases_and_gate_hardware(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            key(client, "1")
            self.assertTrue(dashboard(client)["controller"]["visible"])
            guest = Client(client.url.rsplit(":", 1)[-1], None, None)
            with self.assertRaises(HTTPError) as denied:
                control(guest, "reset_all")
            self.assertEqual(denied.exception.code, 401)
            control(client, "reset_all")
            control(client, "initialize")
            patient_phone, patient = register(client)
            aid = patient_phone.http("/api/patient/help", {})
            old = dashboard(client)
            for stage in range(1, 10):
                control(client, "select", stage)
                state = dashboard(client)
                self.assertEqual(state["scene"], old["scene"])
                self.assertEqual([p["id"] for p in state["patients"]], [p["id"] for p in old["patients"]])
                self.assertEqual([t["id"] for t in state["tasks"]], [t["id"] for t in old["tasks"]])
                self.assertNotIn("reaper_monitor", state)
                self.assertNotIn("visible", state["controller"])
                self.assertFalse(any(e["kind"] == "reaper" for e in state["events"]))
                if stage < 9:
                    key(client, "1")
                    self.assertNotIn("reaper_revealed", dashboard(client))
            key(client, "1", source="virtual")
            self.assertNotIn("reaper_revealed", dashboard(client))
            key(client, "1")
            self.assertTrue(dashboard(client)["reaper_revealed"])
            key(client, "9")
            hidden = dashboard(client)
            self.assertFalse(hidden["controller"]["visible"])
            self.assertIn("summoned", {e["kind"] for e in hidden["reaper_monitor"]["events"]})
            control(client, "select", 8)
            self.assertEqual(dashboard(client)["simulation"]["auto_arrivals"], True)
            self.assertNotIn("reaper_monitor", dashboard(client))
            control(client, "select", 9)
            restored = dashboard(client)
            self.assertFalse(restored["controller"]["visible"])
            self.assertEqual(restored["reaper_monitor"]["events"], hidden["reaper_monitor"]["events"])
            control(client, "reset_all")
            self.assertNotIn("reaper_monitor", dashboard(client))
            self.assertEqual(patient_phone.http("/api/state/patient")["patient"]["id"], patient["id"])
            self.assertEqual(patient_phone.http("/api/state/patient")["task"]["id"], aid["id"])

    def test_actual_clinic_occupancy_produces_aging_without_holds(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            client.http("/api/demo/simulation", {"action": "aging", "aging_interval": 5})
            control(client, "select", 3)
            control(client, "initialize")
            self.assertFalse(dashboard(client)["presentation"]["ready"])
            self.assertEqual(dashboard(client)["clinic_schedule"]["queues"]["general"], [])
            control(client, "arrivals", 0)
            control(client, "run")
            seen = set()
            for _ in range(43):
                state = advance(client, 1)
                queue = state["clinic_schedule"]["queues"]["general"]
                entry = next((p for p in queue if p["level"] == 5), None)
                if entry:
                    seen.add(entry["effective_priority"])
                    self.assertIsNone(entry["hold"])
                    self.assertTrue(all(r["patient_id"] for r in state["rooms"]))
                    for high in (p for p in queue if p["level"] == 2):
                        self.assertLess(high["rank"], entry["rank"])
            self.assertEqual(seen, {3, 4, 5})
            called = advance(client, 25, lambda s: s["performance"]["visits_done"] >= 4)
            self.assertGreaterEqual(called["performance"]["visits_done"], 4)
            control(client, "select", 2)
            self.assertEqual(dashboard(client)["simulation"]["aging_interval"], 5)
            self.assertTrue(dashboard(client)["simulation"]["running"])

    def test_hardware_resume_keeps_reveal_before_initialization(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            control(client, "select", 9)
            key(client, "1")
            revealed = dashboard(client)
            self.assertTrue(revealed["reaper_revealed"])
            self.assertFalse(revealed["simulation"]["configured"])
            key(client, "0")
            running = dashboard(client)
            self.assertTrue(running["simulation"]["running"])
            self.assertEqual(running["scene"], revealed["scene"])
            self.assertTrue(running["controller"]["visible"])

    def test_insufficient_capacity_leaves_the_selected_scene_intact(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            control(client, "select", 1)
            control(client, "initialize")
            control(client, "run")
            for _ in range(106):
                client.core("EXPERIMENT", "arrival", 3, 0, 0, 0)
            control(client, "pause")
            control(client, "select", 4)
            before = dashboard(client)
            self.assertEqual(len(before["patients"]), 112)
            with self.assertRaises(HTTPError) as full:
                control(client, "initialize")
            self.assertEqual(full.exception.code, 409)
            after = dashboard(client)
            for field in ("scene", "patients", "tasks", "capacity", "simulation", "presentation"):
                self.assertEqual(after[field], before[field], field)

    def test_scope_reset_during_parallel_registration(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            control(client, "select", 1)
            control(client, "initialize")
            kept = {p["id"] for p in dashboard(client)["patients"]}
            control(client, "select", 3)
            control(client, "initialize")
            old_scene = dashboard(client)["scene"]

            def register_and_call(index):
                phone, patient = register(client, f"並行掛號 {index}")
                aid = phone.http("/api/patient/help", {})
                return phone, patient, aid

            with ThreadPoolExecutor(max_workers=5) as callers:
                calls = [callers.submit(register_and_call, i) for i in range(5)]
                control(client, "reset_scenario")
                cases = [call.result() for call in calls]
            state = dashboard(client)
            self.assertGreater(state["scene"], old_scene)
            self.assertTrue(kept <= {p["id"] for p in state["patients"]})
            self.assertEqual(len({p["id"] for _, p, _ in cases}), 5)
            self.assertEqual(len({t["id"] for _, _, t in cases}), 5)
            for phone, patient, task in cases:
                self.assertEqual(phone.http("/api/state/patient")["patient"]["id"], patient["id"])
                self.assertEqual(phone.http("/api/state/patient")["task"]["id"], task["id"])
            with self.assertRaises(HTTPError) as stale:
                client.http("/api/demo/controller",
                            dict(key="0", action="press", source="pc", client="1" * 32,
                                 scene=old_scene, instance=state["instance"]))
            self.assertEqual(stale.exception.code, 409)

    def test_ambulance_entry_and_triage_before_normal_transfers(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            control(client, "select", 5)
            control(client, "initialize")
            control(client, "arrivals", 0)
            control(client, "run")
            key(client, "B")
            client.core("EXPERIMENT", "arrival", 4, 1, 0, 0)
            state = dashboard(client)
            cases = {p["level"]: p["id"] for p in state["patients"] if p["ambulance"]}
            self.assertEqual(set(cases), {1, 4})
            self.assertTrue(all(p["location"] == "AMB" and p["movement"] is None and not p["ambulance_triaged"]
                                for p in state["patients"] if p["ambulance"]))
            self.assertEqual({arrival["patient_id"] for arrival in state["ambulance_arrivals"]}, set(cases.values()))
            seen = {i: set() for i in cases.values()}
            trolley = {}
            phases = set()
            for _ in range(60):
                state = advance(client, 1)
                for p in state["patients"]:
                    if p["id"] not in seen:
                        continue
                    seen[p["id"]].add((p["status"], p["location"]))
                    if p["status"] == "triaging":
                        self.assertEqual(p["location"], "AMB")
                        self.assertFalse(p["ambulance_triaged"])
                        trolley.setdefault(p["id"], p["trolley"])
                    if p["status"] in {"moving_er", "moving_bay"}:
                        self.assertTrue(p["ambulance_triaged"])
                        self.assertEqual(p["trolley"], trolley[p["id"]])
                reception = [t for t in state["tasks"] if t.get("reception")]
                phases |= {t["phase"] for t in reception}
                self.assertFalse(any(t["patient_id"] in seen and t["kind"] == "triage" for t in state["tasks"]))
                self.assertFalse(any(p["patient_id"] == cases[1] for p in state["clinic_schedule"]["queues"]["general"]))
            self.assertTrue({"fetch_cart", "to_patient", "ambulance_triage", "done"} <= phases, phases)
            self.assertIn(("moving_er", "AMB"), seen[cases[1]])
            self.assertIn(("waiting", "W01"), seen[cases[4]])

    def test_ambulance_without_a_free_trolley_waits_then_resumes(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            control(client, "select", 5)
            client.http("/api/demo/resources", dict(nurses=3, doctors=3, er=2, triage=2, beds=10, trolleys=1))
            control(client, "continue")
            control(client, "arrivals", 0)
            client.core("EXPERIMENT", "arrival", 1, 1, 0, 0)
            first = advance(client, 35, lambda s: any(p["status"] == "moving_er" for p in s["patients"]))
            self.assertTrue(any(p["status"] == "moving_er" for p in first["patients"]))
            client.core("EXPERIMENT", "arrival", 1, 1, 0, 0)
            state = advance(client, 1)
            arrivals = [p for p in state["patients"] if p["ambulance"]]
            self.assertEqual(len(arrivals), 2)
            pending = next(t for t in state["tasks"] if t.get("reception") and t["wait_reason"] == "trolley")
            waiting = next(p for p in arrivals if p["id"] == pending["patient_id"])
            self.assertEqual((waiting["location"], waiting["movement"]), ("AMB", None))
            supported = advance(client, 20, lambda s: any(t["patient_id"] == waiting["id"] and
                t["kind"] == "support" and t["status"] == "arrived" for t in s["tasks"]))
            self.assertTrue(any(t["patient_id"] == waiting["id"] and t["kind"] == "support" and
                                t["status"] == "arrived" for t in supported["tasks"]))
            received = advance(client, 95, lambda s: any(
                p["id"] == waiting["id"] and p["ambulance_triaged"] for p in s["patients"]))
            self.assertTrue(any(p["id"] == waiting["id"] and p["ambulance_triaged"] for p in received["patients"]))

    def test_configured_patient_url_and_qr_remain_available_before_and_during_presentation(self):
        patient_url = "http://192.0.2.51:3000/patient"
        with patch.dict(os.environ, ER_PATIENT_URL=patient_url), tempfile.TemporaryFile() as log, services(log) as client:
            self.assertEqual(client.http("/api/demo/patient-url")["url"], patient_url)
            control(client, "select", 3)
            guest = Client(client.url.rsplit(":", 1)[-1], None, None)
            self.assertEqual(guest.http("/api/demo/patient-url")["url"], patient_url)
            with guest.opener.open(guest.url + "/api/demo/patient-qr.svg", timeout=5) as qr:
                self.assertEqual(qr.headers.get_content_type(), "image/svg+xml")
                self.assertIn(b"<svg", qr.read())

    def test_er_saturation_and_safe_reset_preserve_loaded_case(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            control(client, "select", 6)
            control(client, "initialize")
            control(client, "arrivals", 0)
            ids = [row["id"] for row in dashboard(client)["presentation"]["cases"]]
            control(client, "run")
            saturated = advance(client, 30, lambda s: s["congestion"]["critical_waiting"] > 0)
            self.assertEqual(saturated["congestion"]["state"], "RED")
            self.assertTrue(saturated["resource_load"]["er_full"])
            self.assertFalse(set(ids) & {p["patient_id"] for p in saturated["clinic_schedule"]["queues"]["general"]})
            moving = advance(client, 25, lambda s: any(t["status"] == "picked_up" for t in s["tasks"]))
            protected = next(t for t in moving["tasks"] if t["status"] == "picked_up")
            with self.assertRaises(HTTPError) as denied:
                control(client, "reset_scenario")
            self.assertEqual(denied.exception.code, 409)
            live = next(t for t in dashboard(client)["tasks"] if t["id"] == protected["id"])
            self.assertEqual((live["status"], live["lease"], live["trolley"]),
                             (protected["status"], protected["lease"], protected["trolley"]))
            operated = advance(client, 190, lambda s: any(
                p["id"] == ids[0] and p["status"] == "recovery" for p in s["patients"]))
            self.assertTrue(any(p["id"] == ids[0] and p["status"] == "recovery" for p in operated["patients"]))
            control(client, "select", 7)
            self.assertTrue(dashboard(client)["presentation"]["ready"])
            control(client, "incident", ids[0], "round")
            control(client, "incident", ids[0], "review")
            before = dashboard(client)["care_statistics"]["reviews"]
            reviewed = advance(client, 40, lambda s: s["care_statistics"]["reviews"] > before)
            self.assertGreater(reviewed["care_statistics"]["reviews"], before)
            control(client, "incident", ids[0], "crisis")
            aid = next(t for t in dashboard(client)["tasks"] if t["patient_id"] == ids[0] and t["kind"] == "aid")
            self.assertTrue(aid["id"])
            critical = advance(client, 35, lambda s: any(
                p["id"] == ids[0] and p["timing"]["confirmed_critical_at_ms"] and
                p["status"] in {"wait_er", "er_reserved", "moving_er"} for p in s["patients"]))
            self.assertTrue(any(p["id"] == ids[0] and p["status"] in {"wait_er", "er_reserved", "moving_er"}
                                for p in critical["patients"]))

    def test_preemption_resume_and_timeout_keep_task_identity(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            control(client, "select", 4)
            control(client, "initialize")
            control(client, "arrivals", 0)
            prepared = dashboard(client)
            working = {t["id"] for t in prepared["tasks"] if t["kind"] == "escort"}
            self.assertEqual(len(working), 9)
            phone = Client(client.url.rsplit(":", 1)[-1], None, None)
            phone.http("/api/state/patient")
            phone.http("/api/patient/register", dict(location="A", symptoms="測試安全搶占"))
            aid = phone.http("/api/patient/help", {})
            during = dashboard(client)
            suspended = next(t for t in during["tasks"] if t["status"] == "suspended")
            self.assertIn(suspended["id"], working)
            self.assertEqual(suspended["interrupted_by"], aid["id"])
            control(client, "run")
            resumed = advance(client, 45, lambda s: s["performance"]["resumed"] > 0)
            self.assertGreater(resumed["performance"]["resumed"], 0)
            self.assertEqual(phone.http("/api/state/patient")["task"]["id"], aid["id"])
            self.assertTrue(any(t["id"] == suspended["id"] and t["status"] != "suspended" for t in resumed["tasks"]))
            control(client, "incident", event="timeout")
            before = dashboard(client)
            timeout_id = max(t["id"] for t in before["tasks"])
            original = next(t for t in before["tasks"] if t["id"] == timeout_id)
            self.assertEqual(original["kind"], "aid")
            after = advance(client, 60, lambda s: s["statistics"]["reassigned"] > 0)
            reassigned = next(t for t in after["tasks"] if t["id"] == timeout_id)
            self.assertNotEqual((original["nurse"], original["lease"]), (reassigned["nurse"], reassigned["lease"]))

    def test_standard_scenarios_still_available_after_exit(self):
        with tempfile.TemporaryFile() as log, services(log) as client:
            control(client, "reset_all")
            control(client, "exit")
            simulation = lambda action, **params: client.http("/api/demo/simulation", dict(action=action, **params))
            for event in ("routine", "critical", "rescue_preempt", "mass", "operation"):
                simulation("event", event=event)
            simulation("reset", initial=5)
            simulation("event", event="scarce")
            self.assertEqual(dashboard(client)["capacity"]["nurses"], 3)
            # Scenario G only injects when the protected transport/support prerequisite is present.
            with self.assertRaises(HTTPError) as protected:
                simulation("event", event="protected")
            self.assertEqual(protected.exception.code, 409)
            simulation("congestion", initial=5, speed=4, low_seconds=5, burst_seconds=5, burst_count=10)
            self.assertEqual(dashboard(client)["simulation"]["phase"], 1)

        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            client.http("/api/demo/simulation", dict(action="reset", initial=5))
            client.http("/api/demo/simulation", dict(action="event", event="operation"))
            client.http("/api/demo/simulation", dict(action="start"))
            loaded = advance(client, 40, lambda s: any(t["status"] == "picked_up" for t in s["tasks"]))
            protected_task = next(t for t in loaded["tasks"] if t["status"] == "picked_up")
            before = loaded["simulation"]["spawned"]
            outcome = client.http("/api/demo/simulation", dict(action="event", event="protected"))
            self.assertEqual(outcome["spawned"], before + 3)
            active = next(t for t in dashboard(client)["tasks"] if t["id"] == protected_task["id"])
            self.assertEqual((active["status"], active["lease"]), ("picked_up", protected_task["lease"]))

    def test_load_hysteresis_and_capacity(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            control(client, "select", 8)
            control(client, "initialize")
            control(client, "arrivals", 0)
            client.http("/api/demo/resources", dict(nurses=6, doctors=2, er=1, triage=1, beds=6, trolleys=3))
            state = dashboard(client)
            load = state["resource_load"]
            self.assertEqual(load["state"], "GREEN")
            self.assertEqual([r["enabled"] for r in load["resources"].values()], [6, 2, 1, 6, 3])
            control(client, "run")
            self.assertEqual(advance(client, 4)["congestion"]["state"], "YELLOW")
            control(client, "incident", event="burst")
            control(client, "incident", event="batch")
            self.assertEqual(advance(client, 1)["congestion"]["state"], "YELLOW")
            high = advance(client, 12, lambda s: s["congestion"]["state"] == "RED")
            self.assertEqual(high["congestion"]["state"], "RED")
            load = high["resource_load"]
            self.assertTrue(0 <= load["queue_pressure"] <= 100)
            expected = .15 * load["queue_pressure"] + sum(
                weight * r["used"] / r["enabled"] for weight, r in zip((25, 20, 20, 10, 10), load["resources"].values()))
            self.assertAlmostEqual(load["score"], expected, places=3)
            recovered = advance(client, 340, lambda s: s["congestion"]["state"] == "GREEN")
            self.assertEqual(recovered["congestion"]["state"], "GREEN")

    def test_bounded_aging_after_600_seconds(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            client.http("/api/demo/resources", dict(nurses=9, doctors=1, er=2, triage=2, beds=10, trolleys=10))
            client.http("/api/demo/simulation", dict(action="start", seed=43, initial=5))
            state = advance(client, 35, lambda s: any(p["status"] == "consulting" for p in s["patients"]))
            blocker = next(p for p in state["patients"] if p["status"] == "consulting")
            client.http(f"/api/staff/visit/{blocker['id']}", dict(action="takeover", role="D01"))
            client.core("EXPERIMENT", "arrival", 5, 0, 0, 0)
            low = max(p["id"] for p in client.core("STATE")["patients"])
            state = advance(client, 645)
            old = next(p for p in state["clinic_schedule"]["queues"]["general"] if p["patient_id"] == low)
            self.assertGreaterEqual(old["wait_seconds"], 600)
            self.assertEqual((old["level"], old["effective_priority"]), (5, 3))
            client.core("EXPERIMENT", "arrival", 2, 0, 0, 0)
            urgent = max(p["id"] for p in client.core("STATE")["patients"])
            state = advance(client, 25)
            queue = {p["patient_id"]: p for p in state["clinic_schedule"]["queues"]["general"]}
            self.assertLess(queue[urgent]["rank"], queue[low]["rank"])


if __name__ == "__main__":
    unittest.main()
