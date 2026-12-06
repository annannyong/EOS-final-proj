"""Role-aware timing, congestion logic, controlled arrivals and LED mock."""

from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "exp"))
from common.services import ROOT, services


class CongestionTest(unittest.TestCase):
    def test_thresholds_and_mock_led(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "thresholds"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", "rpi",
                            "tests/congestion_test.c", "-o", str(binary)], cwd=ROOT, check=True)
            subprocess.run([binary], check=True)
        result = subprocess.run([ROOT / "rpi/er-core", "--led-test"], env={"ER_LED_MODE": "mock"},
                                capture_output=True, text=True, timeout=10, check=True)
        self.assertEqual(result.stderr.splitlines(), [f"LED mock: {color}"
                         for color in ("GREEN", "YELLOW", "RED", "OFF")])

    def test_role_aware_real_travel_duration(self):
        for strategy in ("fixed-order", "eat", "ect"):
            with self.subTest(strategy=strategy), tempfile.TemporaryFile() as log:
                with services(log, experiment=True, strategy=strategy, timing="route", role_aware=True) as client:
                    client.http("/api/demo/resources", dict(nurses=3, doctors=2, er=1, triage=2, beds=4, trolleys=2))
                    client.http("/api/demo/simulation", dict(action="start", seed=31, initial=5))
                    arrivals = {}
                    for second in range(75):
                        if second % 4 == 0:
                            client.core("EXPERIMENT", "arrival", 3, 0, 1, 0)
                        state = client.core("EXPERIMENT", "step", 4)
                        for task in state["tasks"]:
                            if task["kind"] == "triage" and task["priority"] == 3 and task["arrived_ms"] >= 0:
                                arrivals.setdefault(task["id"], task)
                    self.assertTrue(arrivals)
                    first = next(iter(arrivals.values()))
                    self.assertIn(first["nurse"], ("N01", "N02"))
                    self.assertTrue(any(task["approach_ms"] != state["walk_ms"] for task in arrivals.values()))
                    for task in arrivals.values():
                        elapsed = task["arrived_ms"] - task["accepted_ms"]
                        estimate = max(task["approach_ms"], state["walk_ms"])
                        self.assertGreaterEqual(elapsed, estimate)
                        self.assertLess(elapsed, estimate + 500)
                    self.assertEqual(state["capacity"]["nurses"], 3)
                    self.assertGreater(state["nurse_metrics"]["cross_role"], 0)
                    self.assertEqual(sum(state["congestion"]["duration_ms"]), 75000)

    def test_drain_and_scenario_h(self):
        with tempfile.TemporaryFile() as log, services(log, led_mode="mock") as client:
            def sim(action, **params):
                return client.http("/api/demo/simulation", {"action": action, **params})

            def wait_for(predicate, timeout=25):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    state = client.core("STATE")
                    if predicate(state):
                        return state
                    time.sleep(.1)
                self.fail("Simulation did not reach expected state")

            sim("reset", seed=43, initial=5, interval=2, speed=4)
            sim("arrivals", auto_arrivals=False)
            sim("start")
            drained = wait_for(lambda state: state["simulation"]["clock_ms"] >= 12000)
            self.assertEqual(drained["simulation"]["spawned"], 5)
            sim("event", event="ambulance")
            client.http("/api/state/patient")
            patient = client.http("/api/patient/register", {"symptoms": "drain test", "location": "A"})
            self.assertTrue(patient["id"])
            self.assertEqual(client.core("STATE")["simulation"]["spawned"], 6)
            paused = sim("pause")
            self.assertFalse(paused["auto_arrivals"])
            self.assertEqual(client.core("STATE")["simulation"]["clock_ms"], paused["clock_ms"])
            sim("arrivals", auto_arrivals=True)
            self.assertEqual(sim("start")["spawned"], 6)
            wait_for(lambda state: state["simulation"]["spawned"] == 7)
            self.assertTrue(sim("reset", initial=5, speed=4)["auto_arrivals"])
            phase = sim("congestion", seed=43, initial=5, interval=20, low_seconds=8,
                        burst_seconds=8, burst_count=20)
            self.assertEqual(phase["phase"], 1)
            wait_for(lambda state: state["simulation"]["phase"] == 2)
            recovery = wait_for(lambda state: state["simulation"]["phase"] == 3)
            self.assertEqual(recovery["simulation"]["burst_spawned"], 20)
            self.assertGreaterEqual(recovery["congestion"]["queue"], 10)
            self.assertIn(recovery["congestion"]["state"], ("YELLOW", "RED"))
            sim("arrivals", auto_arrivals=False)
            initial = recovery["simulation"]["spawned"]
            completed = wait_for(lambda state: state["performance"]["visits_done"] > 0)
            self.assertEqual(completed["simulation"]["spawned"], initial)
            self.assertEqual(sim("reset", initial=5)["phase"], 0)



if __name__ == "__main__":
    unittest.main()
