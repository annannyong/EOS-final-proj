import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


class KeypadTest(unittest.TestCase):
    def test_matrix_debounce_repeat_ghosting_and_scheduler_queue(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "keypad-test"
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Wpedantic", "-Werror", "-pthread", "-I", "rpi",
                "tests/keypad_test.c", "rpi/keypad_filter.c", "rpi/scheduler.c", "rpi/buzzer.c", "-lm", "-o", binary,
            ], cwd=ROOT, check=True)
            snapshot = json.loads(subprocess.check_output([binary], timeout=5))
            self.assertTrue(snapshot["simulation"]["running"])
            self.assertTrue(snapshot["controller"]["visible"])
            self.assertEqual(snapshot["controller"]["gpio"], "polling")
            self.assertEqual(snapshot["controller"]["last_key"]["source"], "gpio")
            disabled = json.loads(subprocess.check_output([binary, "disabled"], timeout=5))
            self.assertFalse(disabled["simulation"]["running"])
            self.assertFalse(disabled["controller"]["visible"])
            self.assertIsNone(disabled["controller"]["last_key"])
            presentation = json.loads(subprocess.check_output([binary, "presentation"], timeout=5))
            self.assertEqual(presentation["presentation"]["stage"], 9)
            self.assertTrue(presentation["reaper_revealed"])
            self.assertEqual(presentation["controller"]["last_key"]["source"], "gpio")
            self.assertEqual(presentation["reaper_monitor"]["events"][0]["kind"], "summoned")
            self.assertTrue(any(t["source"] == "gpio" and t["kind"] == "site" for t in presentation["tasks"]))
            reset = json.loads(subprocess.check_output([binary, "reset"], timeout=5))
            self.assertEqual(reset["controller"]["gpio"], "polling")
            self.assertEqual(reset["controller"]["last_key"]["key"], "B")
            self.assertTrue(reset["simulation"]["running"])
            self.assertTrue(reset["ambulance_arrivals"])
            self.assertFalse(reset["reaper_revealed"])
            self.assertTrue(any(t["source"] == "gpio" and t["kind"] == "site" for t in reset["tasks"]))
            hardware = subprocess.run([binary, "bell"], timeout=5, capture_output=True, check=True,
                                      env={**os.environ, "ER_BUZZER_MODE": "mock"})
            self.assertIn(b"Buzzer mock: ON kind=gpio", hardware.stderr)
            self.assertIn(b"Buzzer mock: OFF kind=gpio", hardware.stderr)
