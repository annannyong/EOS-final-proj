"""Verify corridor parking, emergency diversion and retained cart identity in Chromium."""

import os
from math import dist

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, staff_page, wait_for_task
from browser_schedule import post
from browser_simulation import coordinates


def main():
    options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
    with sync_playwright() as playwright, playwright.chromium.launch(**options) as browser:
        context = browser.new_context(viewport={"width": 1440, "height": 1000})
        staff = staff_page(context)
        client = context.request
        post(client, "/api/demo/load", scenario="routine")
        post(client, "/api/demo/resources", nurses=3, doctors=2, er=1, triage=2, beds=4, trolleys=1)
        dashboard = context.new_page()
        dashboard.add_init_script("""window.WebSocket = class extends window.WebSocket {
            constructor(...args) { super(...args); window.dashboardSocket = this; }
        }""")
        errors = []
        dashboard.on("pageerror", lambda error: errors.append(str(error)))
        dashboard.goto(BASE + "/dashboard")
        connection = dashboard.locator("#transport")
        expect(connection).to_have_text("WebSocket 已連線")
        expect(dashboard.locator("[data-corridor-bay]")).to_have_count(3)

        def snapshot():
            return client.get(BASE + "/api/state/dashboard").json()

        instance = snapshot()["instance"]

        def register():
            phone = playwright.request.new_context()
            phone.get(BASE + "/api/state/patient")
            return phone, post(phone, "/api/patient/register", symptoms="緊急優先派工驗收", location="A")

        def triage(case, role):
            return post(client, f"/api/staff/triage/{case['id']}/start", role=role, instance=instance)

        def task_action(task, action, **fields):
            return post(client, f"/api/staff/task/{task['id']}", role=task["nurse"],
                        lease=task["lease"], instance=instance, action=action, **fields)

        def task_card(task):
            return dashboard.locator(f'[data-task="{task["id"]}"]')

        _, moved = register()
        intake = triage(moved, "N01")
        expect(task_card(intake)).to_contain_text("檢傷中", timeout=9000)
        task_action(intake, "complete", level=3, needs_bed=True)
        post(client, f"/api/staff/visit/{moved['id']}", role="D02", action="start")
        post(client, f"/api/staff/visit/{moved['id']}", role="D02", action="finish", outcome="bed")
        transfer = next(t for t in snapshot()["tasks"] if t["kind"] == "transport")
        other_nurses = [f"N0{i}" for i in range(1, 4) if f"N0{i}" != transfer["nurse"]]
        other = [register()[1] for _ in other_nurses]
        caller, _ = register()
        cart = dashboard.locator(f'[data-trolley="{transfer["trolley"]}"]')
        task_action(transfer, "accept")
        expect(cart).to_have_attribute("data-stage", "to_patient", timeout=10000)
        for case, role in zip(other, other_nurses):
            triage(case, role)
        aid = post(caller, "/api/patient/help")
        expect(task_card(aid)).to_have_attribute("data-priority", "1")
        expect(task_card(transfer)).to_contain_text("安全停放空推床")
        expect(cart).to_have_attribute("data-stage", "parked_corridor", timeout=8500)
        expect(task_card(aid)).to_contain_text(f"中斷原任務 #{transfer['id']}")
        parked = snapshot()["trolleys"][0]
        assert parked["task_id"] == parked["parking_task_id"] == transfer["id"]
        bay = next(b for b in snapshot()["corridor_bays"] if b["location"] == parked["location"])
        assert coordinates(cart) == bay["point"]
        assert snapshot()["beds"][0]["status"] == "reserved"

        post(client, "/api/demo/simulation", action="reset", seed=43, initial=5, interval=30, speed=1)
        post(client, "/api/demo/simulation", action="start")
        post(client, "/api/demo/simulation", action="pause")
        dashboard.reload(wait_until="domcontentloaded")
        expect(cart).to_have_attribute("data-stage", "parked_corridor")
        dashboard.evaluate("window.dashboardSocket.close()")
        expect(connection).to_have_text("WebSocket 重連中")
        expect(connection).to_have_text("WebSocket 已連線")
        assert coordinates(cart) == bay["point"]

        aid = next(t for t in snapshot()["tasks"] if t["id"] == aid["id"])
        assert aid["nurse"] == transfer["nurse"]
        staff.locator("#role").select_option(aid["nurse"])
        worker = dashboard.locator(f'[data-nurse="{aid["nurse"]}"]')
        worker.evaluate("""actor => {
            window.diversion = {};
            const sample = () => {
                const point = [parseFloat(actor.style.left), parseFloat(actor.style.top)];
                if (actor.dataset.stage === "en_route") window.diversion.after = point;
                else {
                    window.diversion.before = point;
                    requestAnimationFrame(sample);
                }
            };
            sample();
        }""")
        staff.get_by_role("button", name="接單並出發").click()
        moving = next(t for t in snapshot()["tasks"] if t["id"] == aid["id"])
        # The manual return uses wall time and can finish during reload/reconnect.
        assert (moving["origin"], moving["from_return"]) in {(bay["location"], True), ("NS", False)}, moving
        assert moving["preempted_task"] == transfer["id"]
        diversion = dashboard.wait_for_function("() => window.diversion.after && window.diversion").json_value()
        assert dist(diversion["before"], diversion["after"]) < 9, diversion
        expect(worker).to_have_attribute("data-stage", "en_route")
        staff.get_by_role("button", name="已抵達").click()
        staff.get_by_role("button", name="完成評估").click()
        expect(task_card(transfer)).to_contain_text("推床", timeout=8500)
        resumed = next(t for t in snapshot()["tasks"] if t["id"] == transfer["id"])
        assert resumed["trolley"] == transfer["trolley"] and resumed["cart_origin"] == bay["location"]
        assert resumed["lease"] != transfer["lease"]
        wait_for_task(client, resumed, "pickup_ready", timeout=18)
        task_action(resumed, "pickup")
        expect(cart).to_have_attribute("data-rider", moved["code"])
        wait_for_task(client, resumed, "delivery_ready")
        task_action(resumed, "deliver")
        expect(cart).to_have_attribute("data-stage", "available", timeout=10000)
        expect(dashboard.locator('[data-bed="B01"]')).to_have_attribute("data-status", "occupied")
        assert not errors, errors

    print("Chromium：走廊暫放、P1 改道、核心座標、暫停與重連、原車恢復及入住通過")


if __name__ == "__main__":
    main()
