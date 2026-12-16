"""Exercise a paused procedure takeover and its post-treatment diversion in Chromium."""

import os
import re
from math import dist

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, demo_control, staff_page, wait_for_task
from browser_schedule import post
from browser_simulation import coordinates


def main():
    options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
    with sync_playwright() as playwright, playwright.chromium.launch(**options) as browser:
        context = browser.new_context(viewport={"width": 1440, "height": 1000})
        staff = staff_page(context)
        demo_control(staff, "載入 P07 一般看診")
        client = context.request
        screen = context.new_page()
        errors = []
        screen.on("pageerror", lambda error: errors.append(str(error)))
        screen.goto(BASE + "/dashboard")
        expect(screen.locator("#transport")).to_have_text("WebSocket 已連線")

        def state():
            return client.get(BASE + "/api/state/dashboard").json()

        def action(task, step, **fields):
            return post(client, f"/api/staff/task/{task['id']}", role=task["nurse"],
                        lease=task["lease"], instance=state()["instance"], action=step, **fields)

        post(client, "/api/demo/simulation", action="reset", seed=43, initial=5, interval=30, speed=2)
        post(client, "/api/demo/simulation", action="event", event="critical")
        post(client, "/api/demo/simulation", action="start")
        doctor = screen.locator('[data-doctor="D04"]')
        screen.wait_for_function("""() => {
            const actor = document.querySelector('[data-doctor="D04"]');
            return actor.classList.contains("walking") && parseFloat(actor.style.top) < 89;
        }""", timeout=20000)
        post(client, "/api/demo/simulation", action="pause")
        expect(screen.locator("#simulation-status")).to_contain_text("暫停")
        paused = state()
        room = next(r for r in paused["resources"] if r["location"] == "ER01")
        assert not room["doctor_ready"] and not room["support_ready"]
        case = next(p for p in paused["patients"] if p["id"] == room["patient_id"])
        visit = f"/api/staff/visit/{case['id']}"
        too_early = client.post(BASE + visit, data={"role": "D04", "action": "start"})
        assert too_early.status == 409
        staff.locator("#role").select_option("D04")
        expect(staff.get_by_role("button", name="接管診療")).to_be_visible()
        before = coordinates(doctor)
        staff.get_by_role("button", name="接管診療").click()
        screen.wait_for_function("""start => {
            const actor = document.querySelector('[data-doctor="D04"]');
            return Math.hypot(parseFloat(actor.style.left) - start[0],
                parseFloat(actor.style.top) - start[1]) > 2;
        }""", arg=before, timeout=9000)
        nurse_task = next(t for t in state()["tasks"] if t["kind"] == "transport" and t["patient_id"] == case["id"])
        assert not nurse_task["auto_managed"]
        assert nurse_task["status"] in {"assigned", "en_route"}
        if nurse_task["status"] == "assigned":
            action(nurse_task, "accept")
        wait_for_task(client, nurse_task, "pickup_ready", timeout=25)
        action(nurse_task, "pickup")
        wait_for_task(client, nurse_task, "delivery_ready")
        action(nurse_task, "deliver")
        expect(doctor).not_to_have_class(re.compile(r"\bwalking\b"))
        assert coordinates(doctor) == [83.5, 23]
        visitor = screen.locator(f'[data-patient="{case["code"]}"]')
        expect(visitor).to_have_attribute("data-stage", "er_arrived")
        expect(visitor).to_be_visible()
        expect(visitor).to_have_attribute("data-pose", "lying")
        assert dist(coordinates(visitor), [84.9, 30]) < .05
        support = next(t for t in state()["tasks"] if t["kind"] == "support" and t["patient_id"] == case["id"])
        action(support, "accept")
        assert client.post(BASE + f"/api/staff/task/{support['id']}", data={
            "role": support["nurse"], "lease": support["lease"], "instance": paused["instance"], "action": "arrive",
        }).status == 409
        expect(staff.get_by_role("button", name="開始急救")).to_be_disabled()
        wait_for_task(client, support, "arrival_ready")
        action(support, "arrive")
        staff.get_by_role("button", name="開始急救").click()
        expect(screen.locator('[data-clinic-room="ER01"]')).to_contain_text("急救中")
        expect(doctor).to_have_attribute("data-stage", "resuscitating")
        assert coordinates(doctor) == [83.5, 23]
        staff.get_by_label("急救後安排").select_option("leave")
        staff.get_by_role("button", name="完成急救").click()

        worker = screen.locator(f'[data-nurse="{support["nurse"]}"]')
        expect(worker).to_have_attribute("data-stage", "returning")
        screen.wait_for_function("""id => {
            const actor = document.querySelector(`[data-nurse="${id}"]`);
            return actor.dataset.stage === "returning" && parseFloat(actor.style.top) > 32;
        }""", arg=support["nurse"], timeout=6000)
        patient_phone = playwright.request.new_context()
        patient_phone.get(BASE + "/api/state/patient")
        candidate = post(patient_phone, "/api/patient/register", symptoms="返站途中改道", location="A")
        worker.evaluate("""actor => {
            window.nurseTurn = {};
            const point = () => [parseFloat(actor.style.left), parseFloat(actor.style.top)];
            const capture = () => {
                if (actor.dataset.stage === "returning") window.nurseTurn.before = point();
                if (actor.dataset.stage === "to_triage") window.nurseTurn.after = point();
                else requestAnimationFrame(capture);
            };
            capture();
        }""")
        next_task = post(client, f"/api/staff/triage/{candidate['id']}/start", role=support["nurse"],
                         instance=state()["instance"])
        assert next_task["from_return"] and next_task["origin"] == "ER01"
        turn = screen.wait_for_function("() => window.nurseTurn.after && window.nurseTurn").json_value()
        assert dist(turn["before"], turn["after"]) < 8, (turn, next_task["origin_elapsed"])
        expect(worker).to_have_attribute("data-stage", "triaging", timeout=9000)
        action(next_task, "complete", level=3)
        expect(worker).to_have_attribute("data-stage", "returning")
        expect(worker).to_have_attribute("data-stage", "available", timeout=9000)
        homes = [[41, 75], [46, 75], [51, 75], [43, 80], [49, 80], [40, 67], [52, 67], [42, 71], [50, 71]]
        assert coordinates(worker) == homes[int(support["nurse"][1:]) - 1]
        assert not errors, errors
    print("Chromium：暫停後人工接管、急救三方到站、護理師返站與途中改道通過")


if __name__ == "__main__":
    main()
