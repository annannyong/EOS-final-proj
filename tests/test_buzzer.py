"""Verify that confirmed Core events drive audio on a separate real-time thread."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time
import unittest
from unittest.mock import patch

from test_presentation import advance, control, dashboard, key, register, services

ROOT = Path(__file__).resolve().parents[1]
PATTERN = re.compile(r"Buzzer mock: (ON|OFF) kind=(\w+) id=(\d+) t_ms=(\d+) level=([01])")


def tones(text):
    return [(edge, kind, int(event), int(at), int(level))
            for edge, kind, event, at, level in PATTERN.findall(text)]


def wait_tones(log, count, seconds=5):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        events = tones(os.pread(log.fileno(), 256 * 1024, 0).decode())
        if len(events) >= count:
            return events
        time.sleep(.015)
    raise AssertionError(f"Expected at least {count} buzzer transitions, observed {events}")


class BuzzerTest(unittest.TestCase):
    def test_cli_pulses_polarity_and_off_mode(self):
        for active_low in (0, 1):
            result = subprocess.run([ROOT / "rpi/er-core", "--buzzer-test"], check=True, timeout=8,
                                    capture_output=True, text=True,
                                    env={**os.environ, "ER_BUZZER_MODE": "mock",
                                         "ER_BUZZER_ACTIVE_LOW": str(active_low), "ER_BUZZER_DURATION_MS": "1000"})
            log = tones(result.stderr)
            self.assertEqual([kind for _, kind, *_ in log], ["test", "test"] + ["ambulance"] * 4)
            self.assertEqual([level for *_, level in log], [1 - active_low, active_low] * 3)
            for index, expected in enumerate((1000, 200, 200, 200, 200)):
                self.assertAlmostEqual(log[index + 1][3] - log[index][3], expected, delta=180)
        disabled = subprocess.run([ROOT / "rpi/er-core", "--buzzer-test"], timeout=5, capture_output=True,
                                  env={**os.environ, "ER_BUZZER_MODE": "off"})
        self.assertNotEqual(disabled.returncode, 0)
        self.assertNotIn(b"Buzzer mock:", disabled.stderr)

    def test_overlapping_phone_sos_coalesce_while_scheduler_responds(self):
        with patch.dict(os.environ, ER_BUZZER_MODE="mock", ER_BUZZER_DURATION_MS="1000"):
            with tempfile.TemporaryFile() as log, services(log) as client:
                phones = [register(client, f"測試 SOS {i}")[0] for i in range(3)]
                self.assertEqual(os.pread(log.fileno(), 4096, 0).count(b"Buzzer mock:"), 0)
                start = time.monotonic()
                first = phones[0].http("/api/patient/help", {})
                wait_tones(log, 1)
                self.assertLess(time.monotonic() - start, .9)
                deadlines = []
                ids = {first["id"]}
                for i in range(1, 3):
                    time.sleep(max(0, start + .30 * i - time.monotonic()))
                    now = time.monotonic()
                    ids.add(phones[i].http("/api/patient/help", {})["id"])
                    deadlines.append((now, time.monotonic()))
                    self.assertLess(time.monotonic() - now, .9)
                self.assertEqual(len(ids), 3)
                self.assertTrue(ids <= {t["id"] for t in dashboard(client)["tasks"]})
                while time.monotonic() < start + 1.05:
                    self.assertEqual(phones[0].http("/api/patient/help", {})["id"], first["id"])
                    time.sleep(.04)
                edges = wait_tones(log, 2)
                self.assertEqual([e[:2] for e in edges], [("ON", "sos"), ("OFF", "sos")])
                latest, returned = deadlines[-1]
                self.assertGreaterEqual(edges[-1][3], int(latest * 1000) + 970)
                self.assertLessEqual(edges[-1][3], int(returned * 1000) + 1800)

    def test_staff_test_bell_sounds_once_and_gpios_unavailable_is_nonfatal(self):
        with patch.dict(os.environ, ER_BUZZER_MODE="mock", ER_BUZZER_DURATION_MS="250"):
            with tempfile.TemporaryFile() as log, services(log) as client:
                task = client.http("/api/demo/bell", {})
                self.assertEqual(client.http("/api/demo/bell", {})["id"], task["id"])
                edges = wait_tones(log, 2)
                self.assertEqual([row[:3] for row in edges], [("ON", "staff", task["id"]), ("OFF", "staff", task["id"])])
        with patch.dict(os.environ, ER_BUZZER_MODE="gpio", ER_BUZZER_LINE="18"):
            with tempfile.TemporaryFile() as log, services(log) as client:
                self.assertTrue(dashboard(client)["online"])
                self.assertIn(b"Buzzer disabled", os.pread(log.fileno(), 4096, 0))

    def test_ambulance_live_pulses_and_reset_shuts_off_simulation_alert(self):
        with patch.dict(os.environ, ER_BUZZER_MODE="mock"):
            with tempfile.TemporaryFile() as log:
                with services(log) as client:
                    control(client, "select", 5)
                    control(client, "initialize")
                    control(client, "incident", event="ambulance")
                    edges = wait_tones(log, 4)
                    self.assertEqual([e[:2] for e in edges], [
                        ("ON", "ambulance"), ("OFF", "ambulance"), ("ON", "ambulance"), ("OFF", "ambulance")])
                    self.assertTrue(all(140 <= b[3] - a[3] <= 370 for a, b in zip(edges, edges[1:])))
                    control(client, "incident", event="ambulance")
                    active = wait_tones(log, 5)[-1]
                    control(client, "reset_scenario")
                    cancelled = wait_tones(log, 6)[-1]
                    self.assertEqual(cancelled[:2], ("OFF", "ambulance"))
                    self.assertLess(cancelled[3] - active[3], 350)
                    phone, _ = register(client)
                    aid = phone.http("/api/patient/help", {})
                    self.assertEqual(wait_tones(log, 7)[-1][:3], ("ON", "sos", aid["id"]))
                log.seek(0)
                self.assertEqual(tones(log.read().decode())[-1][:2], ("OFF", "sos"))


    def test_red_is_a_transition_and_does_not_replay_on_snapshot(self):
        with patch.dict(os.environ, ER_BUZZER_MODE="mock", ER_BUZZER_DURATION_MS="250"):
            with tempfile.TemporaryFile() as log, services(log, experiment=True, led_mode="mock") as client:
                control(client, "select", 8)
                control(client, "initialize")
                control(client, "incident", event="batch")
                control(client, "incident", event="batch")
                control(client, "run")
                self.assertEqual(advance(client, 4)["congestion"]["state"], "RED")
                self.assertEqual([e[:2] for e in wait_tones(log, 2)], [("ON", "red"), ("OFF", "red")])
                for _ in range(5):
                    self.assertEqual(dashboard(client)["resource_load"]["state"], "RED")
                self.assertEqual(len(tones(os.pread(log.fileno(), 8192, 0).decode())), 2)

    def test_reaper_only_sounds_after_a_hit_creates_an_assessment(self):
        with patch.dict(os.environ, ER_BUZZER_MODE="mock", ER_BUZZER_DURATION_MS="220"):
            with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
                client.http("/api/demo/load", {"scenario": "consult"})
                control(client, "select", 9)
                key(client, "1")
                key(client, "A")
                self.assertFalse(tones(os.pread(log.fileno(), 8192, 0).decode()))
                control(client, "run")
                control(client, "arrivals", 0)
                key(client, "3")
                key(client, "5")

                for _ in range(35):
                    advance(client, 1)
                    if key(client, "A")["attack_state"] == "swinging":
                        break
                else:
                    self.fail("Tracking did not bring the target into range")
                self.assertFalse(tones(os.pread(log.fileno(), 8192, 0).decode()))
                hit = advance(client, 6, lambda s: any(e["kind"] == "hit" for e in s["reaper_monitor"]["events"]))
                event = next(e for e in hit["reaper_monitor"]["events"] if e["kind"] == "hit")
                self.assertTrue(any(t["id"] == event["task_id"] and t["source"] == "reaper" for t in hit["tasks"]))
                self.assertEqual([e[:3] for e in wait_tones(log, 2)],
                                 [("ON", "assessment", event["task_id"]), ("OFF", "assessment", event["task_id"])])

    def test_observation_critical_uses_confirmation_not_request(self):
        with patch.dict(os.environ, ER_BUZZER_MODE="mock", ER_BUZZER_DURATION_MS="220"):
            with tempfile.TemporaryFile() as log, services(log, experiment=True) as client:
                control(client, "select", 7)
                control(client, "initialize")
                control(client, "arrivals", 0)
                control(client, "run")
                ward = advance(client, 75, lambda s: any(p["status"] == "bed" for p in s["patients"]))
                patient = next(p for p in ward["patients"] if p["status"] == "bed")
                self.assertFalse(tones(os.pread(log.fileno(), 8192, 0).decode()))
                control(client, "incident", patient["id"], "crisis")
                self.assertFalse(tones(os.pread(log.fileno(), 8192, 0).decode()))
                advance(client, 28)
                self.assertEqual([e[:3] for e in wait_tones(log, 2)],
                                 [("ON", "observation", patient["id"]), ("OFF", "observation", patient["id"])])
