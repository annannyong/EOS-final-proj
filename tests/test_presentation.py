"""Exercise the presentation and load model through the real Core and FastAPI."""
import sys
import tempfile
import unittest
from pathlib import Path
from urllib.error import HTTPError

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


class PresentationTest(unittest.TestCase):
    def test_stage_navigation_keeps_real_cases_tasks_and_history(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            key(client, "1")
            self.assertTrue(dashboard(client)["controller"]["visible"])
            guest = Client(client.url.rsplit(":", 1)[-1], None, None)
            with self.assertRaises(HTTPError) as denied:
                control(guest, "reset")
            self.assertEqual(denied.exception.code, 401)
            control(client, "reset")
            initial = dashboard(client)
            self.assertEqual(initial["simulation"]["spawned"], 5)
            self.assertEqual(initial["simulation"]["speed"], 1)
            self.assertFalse(initial["simulation"]["auto_arrivals"])
            self.assertEqual(tuple(initial["capacity"].values()), (9, 3, 2, 2, 10, 10))
            guest.http("/api/state/patient")
            patient = guest.http("/api/patient/register", dict(location="A", symptoms="演示掛號"))
            aid = guest.http("/api/patient/help", {})
            for stage in range(1, 11):
                control(client, "prepare", stage)
                before = dashboard(client)
                control(client, "prepare", stage)
                after = dashboard(client)
                self.assertEqual(before["scene"], after["scene"])
                self.assertEqual([p["id"] for p in before["patients"]], [p["id"] for p in after["patients"]])
                self.assertEqual([t["id"] for t in before["tasks"]], [t["id"] for t in after["tasks"]])
                self.assertIn(patient["id"], {p["id"] for p in after["patients"]})
                self.assertIn(aid["id"], {t["id"] for t in after["tasks"]})
                self.assertFalse(after["simulation"]["running"])
                self.assertFalse(after["reaper_revealed"])
                self.assertNotIn("reaper_monitor", after)
                self.assertNotIn("visible", after["controller"])
                self.assertFalse(any(e["kind"] == "reaper" for e in after["events"]))
                if stage != 9:
                    key(client, "1")
                    self.assertFalse(dashboard(client)["reaper_revealed"])
            control(client, "prepare", 9)
            key(client, "1", source="virtual")
            self.assertFalse(dashboard(client)["reaper_revealed"])
            control(client, "speed", 4)
            key(client, "1")
            self.assertTrue(dashboard(client)["reaper_revealed"])
            self.assertTrue(dashboard(client)["controller"]["visible"])
            key(client, "9")
            hidden = dashboard(client)
            self.assertFalse(hidden["controller"]["visible"])
            self.assertTrue(hidden["reaper_revealed"])
            self.assertIn("summoned", {e["kind"] for e in hidden["reaper_monitor"]["events"]})
            control(client, "prepare", 10)
            control(client, "run")
            self.assertTrue(dashboard(client)["reaper_revealed"])
            control(client, "reset")
            reset = dashboard(client)
            self.assertFalse(reset["reaper_revealed"])
            self.assertNotIn("reaper_monitor", reset)
            self.assertEqual(guest.http("/api/state/patient")["patient"]["id"], patient["id"])
            self.assertEqual(guest.http("/api/state/patient")["task"]["id"], aid["id"])

    def test_priority_transport_er_and_observation_through_scheduler(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            control(client, "reset")
            control(client, "prepare", 3)
            state = dashboard(client)
            group = {p["id"] for p in state["presentation"]["cases"]}
            queue = lambda s: [p for p in s["clinic_schedule"]["queues"]["general"] if p["patient_id"] in group]
            self.assertEqual([p["effective_priority"] for p in queue(state)], [2, 3, 4, 5])
            control(client, "run")
            aged = advance(client, 11)
            self.assertEqual([(p["level"], p["effective_priority"]) for p in queue(aged)],
                             [(2, 2), (5, 3), (4, 3), (3, 3)])
            control(client, "prepare", 4)
            transport_case = dashboard(client)["presentation"]["cases"][0]["id"]
            control(client, "run")
            statuses, cart_states = set(), set()
            for _ in range(95):
                state = advance(client, 1)
                case = next(p for p in state["patients"] if p["id"] == transport_case)
                statuses.add(case["status"])
                cart_states |= {t["status"] for t in state["tasks"]
                                if t["patient_id"] == transport_case and t["kind"] == "transport"}
                if case["status"] == "bed" and any(t["patient_id"] == transport_case and t["kind"] == "transport"
                                                     and t["status"] == "done" for t in state["tasks"]):
                    break
            self.assertTrue({"consulting", "bed_reserved", "moving_bed", "bed"} <= statuses, statuses)
            self.assertTrue({"en_route", "picked_up", "returning", "done"} <= cart_states, cart_states)
            control(client, "prepare", 6)
            critical = [p["id"] for p in dashboard(client)["presentation"]["cases"]]
            control(client, "run")
            full = advance(client, 12, lambda s: s["congestion"]["critical_waiting"] > 0)
            self.assertEqual(full["congestion"]["state"], "RED")
            self.assertTrue(full["resource_load"]["er_full"])
            self.assertTrue(full["clinic_schedule"]["queues"]["er"])
            self.assertFalse(set(critical) & {r["patient_id"] for r in full["clinic_schedule"]["queues"]["general"]})
            operated = advance(client, 90, lambda s: any(
                p["id"] == critical[0] and p["status"] == "surgery" for p in s["patients"]))
            self.assertTrue(any(p["id"] == critical[0] and p["status"] == "surgery" for p in operated["patients"]))
            recovered = advance(client, 75, lambda s: any(
                p["id"] == critical[0] and p["status"] == "recovery" for p in s["patients"]))
            self.assertTrue(any(p["id"] == critical[0] and p["status"] == "recovery" for p in recovered["patients"]))
            control(client, "prepare", 7)
            self.assertTrue(dashboard(client)["presentation"]["cases"])
            before_review = dashboard(client)["care_statistics"]["reviews"]
            control(client, "incident", critical[0], "review")
            control(client, "run")
            reviewed = advance(client, 45, lambda s: s["care_statistics"]["reviews"] > before_review)
            self.assertGreater(reviewed["care_statistics"]["reviews"], before_review)
            control(client, "incident", critical[0], "crisis")
            self.assertTrue(any(p["id"] == critical[0] and p["level"] == 1 for p in dashboard(client)["patients"]))

    def test_preemption_resume_and_timeout_keep_task_identity(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
            control(client, "reset")
            control(client, "prepare", 5)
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
            control(client, "reset")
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
            control(client, "reset")
            control(client, "prepare", 8)
            client.http("/api/demo/resources", dict(nurses=6, doctors=2, er=1, triage=1, beds=6, trolleys=3))
            state = dashboard(client)
            load = state["resource_load"]
            self.assertEqual(load["state"], "GREEN")
            self.assertEqual([r["enabled"] for r in load["resources"].values()], [6, 2, 1, 6, 3])
            control(client, "run")
            self.assertEqual(advance(client, 4)["congestion"]["state"], "YELLOW")
            control(client, "incident", event="red")
            self.assertEqual(advance(client, 1)["congestion"]["state"], "YELLOW")
            high = advance(client, 4, lambda s: s["congestion"]["state"] == "RED")
            self.assertEqual(high["congestion"]["state"], "RED")
            load = high["resource_load"]
            self.assertTrue(0 <= load["queue_pressure"] <= 100)
            expected = .15 * load["queue_pressure"] + sum(
                weight * r["used"] / r["enabled"] for weight, r in zip((25, 20, 20, 10, 10), load["resources"].values()))
            self.assertAlmostEqual(load["score"], expected, places=3)
            recovered = advance(client, 180, lambda s: s["congestion"]["state"] == "GREEN")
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
