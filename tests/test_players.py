"""Real scheduler leases, human/NPC handoffs and competing claims."""
from concurrent.futures import ThreadPoolExecutor
import tempfile
import unittest
from urllib.error import HTTPError

from test_presentation import Client, advance, dashboard, key, register, services
from test_final_demo import act


def staff(client, role):
    return client.http("/api/state/staff?role=" + role)


def player(client, role, action, state=None, **options):
    state = state or staff(client, role)
    return client.http("/api/staff/control", dict(role=role, instance=state["instance"],
                       version=state["member"].get("control_version", 0), action=action, **options))


def confirm(client, state):
    task = state["tasks"][0]
    return player(client, state["role"], "confirm", state, target=task["id"], lease=task["lease"], phase=task["status"])


def other(client):
    return Client(client.url.rsplit(":", 1)[-1], None, None)


class PlayerTest(unittest.TestCase):
    def reject(self, status, operation, *args, **kwargs):
        with self.assertRaises(HTTPError) as error:
            operation(*args, **kwargs)
        self.assertEqual(error.exception.code, status)

    def test_guest_access_competing_claims_and_revocation(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as admin:
            act(admin, "prepare", 1)
            users = [other(admin), other(admin)]
            roles = ["N03", "N04"]
            self.reject(403, users[0].http, "/api/staff/join", {})

            def access(registration, guests):
                admin.http("/api/demo/access", dict(instance=dashboard(admin)["instance"],
                           registration=registration, guests=guests))

            access(False, True)
            self.reject(409, register, admin)
            for c in users:
                c.http("/api/staff/join", {})
                self.assertTrue(all(r.startswith("N") for r in staff(c, roles[0])["roles"]))
                self.reject(401, c.http, "/api/demo/access", dict(instance=dashboard(admin)["instance"],
                            registration=True, guests=True))

            def race(operation):
                def attempt(i):
                    try:
                        operation(i)
                        return 200
                    except HTTPError as error:
                        return error.code
                with ThreadPoolExecutor(2) as pool:
                    result = list(pool.map(attempt, range(2)))
                self.assertEqual(sorted(result), [200, 409])
                return result.index(200)

            before = [staff(c, roles[0]) for c in users]
            winner = race(lambda i: player(users[i], roles[0], "Manual", before[i], display_id="小星"))
            users[0], users[winner] = users[winner], users[0]
            player(users[1], roles[1], "Manual", display_id="小星")
            self.assertFalse(staff(users[1], roles[0])["mine"])
            self.assertNotIn("control_owner", str(dashboard(admin)))
            self.assertNotIn("control_owner", str(staff(users[0], roles[0])))
            act(admin, "run")
            advance(admin, 5)
            states = [staff(c, r) for c, r in zip(users, roles)]
            offers = [o for o in states[0]["offers"] if o["kind"] == "triage"]
            self.assertGreaterEqual(len(offers), 2)
            offer = offers[-1]

            def claim(i, destination):
                player(users[i], roles[i], "claim", states[i], target=offer["id"],
                       lease=offer["lease"], phase=offer["kind"], destination=destination)

            self.reject(409, claim, 0, "ER01")
            winner = race(lambda i: claim(i, offer["destination"]))
            user, role = users[winner], roles[winner]
            selected = staff(user, role)
            task = selected["tasks"][0]
            self.assertTrue(task["claimed"])
            self.assertEqual(task["location"], offer["destination"])
            self.assertEqual(task["status"], "en_route")
            self.reject(409, confirm, users[1 - winner], selected)
            self.reject(409, confirm, user, selected)
            advance(admin, 8)
            arrived = staff(user, role)
            self.assertEqual(arrived["tasks"][0]["status"], "arrived")
            confirm(user, arrived)
            self.reject(409, confirm, user, arrived)
            access(True, False)
            self.assertFalse(staff(user, role)["authenticated"])
            self.assertFalse(any(m.get("controlled") for m in dashboard(admin)["staff"]))
            register(admin)

    def test_assisted_timeout_reassignment_and_automatic_doctors(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as c:
            act(c, "prepare", 1)
            self.reject(403, player, c, "D01", "Manual")
            self.reject(409, c.http, "/api/staff/visit/1",
                        {"role": "D01", "action": "takeover"})
            player(c, "N01", "Assisted")
            act(c, "run")
            advance(c, 6)
            assigned = staff(c, "N01")
            task = assigned["tasks"][0]
            self.assertEqual(task["status"], "assigned")
            for _ in range(3):
                player(c, "N01", "heartbeat")
                advance(c, 10)
            replacement = next(t for t in dashboard(c)["tasks"] if t["id"] == task["id"])
            self.assertNotEqual(replacement["nurse"], "N01")
            self.assertNotEqual(replacement["lease"], task["lease"])
            self.reject(409, confirm, c, assigned)
            self.assertTrue(any(e["kind"] == "timeout" for e in dashboard(c)["events"]))

    def test_loaded_cart_mode_switch_disconnect_and_reconnect(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as c:
            act(c, "prepare", 5)
            act(c, "run")
            key(c, "B")
            state = advance(c, 45, lambda s: any(t.get("phase") == "ambulance_triage" for t in s["tasks"]))
            reception = next(t for t in state["tasks"] if t.get("phase") == "ambulance_triage")
            role = reception["nurse"]
            player(c, role, "Assisted")
            advance(c, 2)
            confirm(c, staff(c, role))
            waiting = staff(c, role)
            self.assertEqual(waiting["member"]["location"], "AMB")
            self.assertEqual(waiting["tasks"][0]["status"], "assigned")
            confirm(c, waiting)
            self.reject(409, confirm, c, waiting)
            advance(c, 1)
            confirm(c, staff(c, role))
            loaded = staff(c, role)
            task = loaded["tasks"][0]
            self.assertEqual(task["status"], "picked_up")
            self.assertEqual(task["trolley"], reception["trolley"])
            for mode in ("Manual", "Auto", "Assisted"):
                player(c, role, mode)
                current = staff(c, role)["tasks"][0]
                for field in ("id", "lease", "trolley", "nurse", "patient_id", "status", "arrival_at"):
                    self.assertEqual(current[field], task[field])
            self.reject(409, confirm, c, loaded)
            advance(c, 16)
            restored = staff(c, role)
            self.assertFalse(restored["mine"])
            self.assertEqual(restored["member"]["mode"], "Auto")
            self.assertFalse(any(t["id"] == task["id"] and t["status"] == "picked_up"
                                 for t in dashboard(c)["tasks"]))
            player(c, role, "Manual")
            self.assertTrue(staff(c, role)["mine"])

    def test_manual_queue_respects_emergency_and_resumes_after_release(self):
        with tempfile.TemporaryFile() as log, services(log, experiment=True) as c:
            act(c, "prepare", 1)
            act(c, "run")
            player(c, "N03", "Manual")
            phone, p = register(c)
            work = phone.http("/api/patient/nursing-help", {})
            offers = staff(c, "N03")["offers"]
            offer = next(o for o in offers if o["kind"] == "nursing_help" and o["patient_id"] == p["id"])
            self.assertEqual(offer["id"], work["id"])
            options = dict(target=work["id"], lease=work["lease"], destination=offer["destination"])
            self.reject(409, player, c, "N03", "claim", phase="round", **options)
            player(c, "N03", "claim", phase=offer["kind"], **options)
            claimed = staff(c, "N03")["tasks"][0]
            self.assertEqual(claimed["status"], "en_route")
            player(c, "N03", "Auto")
            finished = advance(c, 25, lambda s: any(t["id"] == work["id"] and t["status"] == "done"
                                                      for t in s["tasks"]))
            task = next(t for t in finished["tasks"] if t["id"] == work["id"])
            self.assertEqual(task["status"], "done")
            self.assertEqual(claimed["lease"], task["lease"])
            act(c, "prepare", 4, confirm=True)
            old = next(t for t in dashboard(c)["tasks"] if t["status"] == "returning")
            player(c, old["nurse"], "Manual")
            act(c, "run")
            act(c, "incident", event="bell")
            emergency = next(t for t in dashboard(c)["tasks"] if t["preempted_task"] == old["id"])
            self.assertFalse(emergency["claimed"])
            self.assertLessEqual(emergency["priority"], 1)
            self.assertEqual(staff(c, old["nurse"])["tasks"][0]["status"], "parking_cart")
            self.assertFalse(staff(c, old["nurse"])["offers"])
            player(c, old["nurse"], "Auto")
            resumed = advance(c, 75, lambda s: any(t["id"] == old["id"] and t["status"] == "done"
                                                     for t in s["tasks"]))
            self.assertTrue(any(t["id"] == old["id"] and t["status"] == "done" for t in resumed["tasks"]))
