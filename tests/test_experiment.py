"""PC integration coverage for experiment controls and repeated live resets."""

from pathlib import Path
import sys
import tempfile
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "exp"))
from common.runner import observe, workload
from common.services import services


class ExperimentTest(unittest.TestCase):
    def test_clock_and_paired_strategies(self):
        trace = {row["second"]: row for row in workload(31, [[4, 75, 6]])}
        assignments = {}
        for strategy in ("original", "eat", "ect"):
            with self.subTest(strategy=strategy), tempfile.TemporaryFile() as log:
                with services(log, experiment=True, strategy=strategy) as client:
                    client.http("/api/demo/simulation", {"action": "start", "seed": 31, "initial": 5})
                    first = client.core("STATE")
                    origin = first["clock_ms"]
                    self.assertEqual(client.core("STATE")["clock_ms"], origin)
                    tasks = {}
                    for second in range(85):
                        if second in trace:
                            row = trace[second]
                            client.core("EXPERIMENT", "arrival", row["level"], row["ambulance"],
                                        row["needs_bed"], row["delay_ms"])
                        state = client.core("EXPERIMENT", "step", 4)
                        observe(state, tasks, origin)
                    self.assertEqual(state["simulation"]["clock_ms"], 85000)
                    self.assertEqual(state["simulation"]["spawned"], 5 + len(trace))
                    self.assertEqual(state["capacity"], first["capacity"])
                    self.assertTrue(any(task["priority_at_creation"] <= 1 for task in tasks.values()))
                    assignments[strategy] = [task["nurse"] for task in tasks.values()
                                             if task["kind"] == "triage" and task["nurse"]]
        self.assertEqual(assignments["original"][0], "N01")
        self.assertNotEqual(assignments["original"], assignments["eat"])
        self.assertNotEqual(assignments["eat"], assignments["ect"])

    def test_repeated_reset_while_polling_preserves_phone_session(self):
        with tempfile.TemporaryFile() as log, services(log) as client:
            with self.assertRaisesRegex(RuntimeError, "transition"):
                client.core("EXPERIMENT", "step", 4)
            client.http("/api/state/patient")
            patient = client.http("/api/patient/register", {"symptoms": "reset stress", "location": "A"})
            instance = client.core("STATE")["instance"]
            errors = []
            stop = threading.Event()

            def poll():
                while not stop.wait(.02):
                    try:
                        if client.core("STATE")["instance"] != instance:
                            errors.append("Core instance replaced")
                            break
                    except Exception as error:
                        errors.append(repr(error))
                        break

            thread = threading.Thread(target=poll)
            thread.start()
            try:
                for iteration in range(60):
                    params = {"seed": 43 + iteration, "initial": 5 + iteration % 26, "interval": 2, "speed": 4}
                    for action in ("reset", "start"):
                        client.http("/api/demo/simulation", {**params, "action": action})
                    if iteration % 5 == 0:
                        for event in ("ambulance", "surge"):
                            client.http("/api/demo/simulation", {"action": "event", "event": event})
                        stop.wait(.3)
                    client.http("/api/demo/simulation", {"action": "pause"})
                    self.assertEqual(client.core("STATE")["instance"], instance)
            finally:
                stop.set()
                thread.join()
            self.assertFalse(errors, errors)
            self.assertEqual(client.http("/api/state/patient")["patient"]["id"], patient["id"])


if __name__ == "__main__":
    unittest.main()
