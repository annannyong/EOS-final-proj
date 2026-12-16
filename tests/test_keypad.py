import json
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
                "tests/keypad_test.c", "rpi/keypad_filter.c", "rpi/scheduler.c", "-lm", "-o", binary,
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
