"""Exercise case selection, camera, resource links and event feedback with real WebSockets."""

import os
import re

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, staff_page, wait_for_task
from browser_schedule import post


def main():
    options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
    with sync_playwright() as playwright, playwright.chromium.launch(**options) as browser:
        context = browser.new_context(viewport={"width": 1440, "height": 1000})
        staff_page(context)
        post(context.request, "/api/demo/load", scenario="preempt")
        screen = context.new_page()
        screen.add_init_script("""window.WebSocket = class extends window.WebSocket {
            constructor(...args) { super(...args); window.dashboardSocket = this; }
        }""")
        errors = []
        screen.on("pageerror", lambda error: errors.append(str(error)))
        screen.goto(BASE + "/dashboard?developer=1")
        expect(screen.locator("#transport")).to_have_text("WebSocket 已連線")
        details = screen.locator("#case-details")
        search = screen.locator('#case-search [name="person"]')
        camera = screen.locator("#case-camera")
        target = screen.locator('[data-patient="P07"]')
        expect(target).to_be_visible()
        original_pose = target.evaluate("actor => [actor.style.left, actor.style.top]")
        target.locator("b").click()
        expect(details).to_contain_text("P07")
        expect(target).to_have_class(re.compile(r"\bcase-highlight\b"))
        expect(screen.locator('[data-doctor="D01"]')).to_have_class(re.compile(r"\bcase-dim\b"))
        expect(camera).to_have_value("focus")
        screen.wait_for_function("document.querySelector('#floor').style.transform.includes('scale(1.65)')")
        assert target.evaluate("actor => [actor.style.left, actor.style.top]") == original_pose

        camera.select_option("follow")
        screen.evaluate("window.dashboardSocket.close()")
        expect(screen.locator("#transport")).to_have_text("WebSocket 重連中")
        expect(screen.locator("#transport")).to_have_text("WebSocket 已連線")
        expect(details).to_contain_text("P07")
        expect(camera).to_have_value("follow")
        camera.select_option("overview")
        post(context.request, "/api/demo/load", scenario="preempt")
        expect(details).to_be_hidden()

        phone = playwright.request.new_context()
        phone.get(BASE + "/api/state/patient")
        post(phone, "/api/demo/claim/P07")
        aid = post(phone, "/api/patient/help")
        assert aid["preempted_task"], aid
        search.fill("P07")
        search.press("Enter")
        expect(details).to_contain_text(f"中斷原任務 #{aid['preempted_task']}")
        expect(screen.locator("#case-hint")).to_have_class("active")
        expect(screen.locator("#events [data-select-case='P07']").first).to_be_visible()
        screen.locator("#case-clear").click()
        expect(details).to_be_hidden()
        screen.locator("#events [data-select-case='P07']").first.click()
        expect(details).to_contain_text("P07")
        post(context.request, "/api/demo/load", scenario="routine")
        expect(details).to_be_hidden()
        expect(camera).to_have_value("overview")
        expect(search).to_have_value("")

        initial = dict(seed=43, initial=5, interval=30, speed=1)
        post(context.request, "/api/demo/simulation", action="reset", **initial)
        hud = screen.locator("#simulation-hud")
        expect(hud).to_have_text("PAUSED")
        expect(hud).to_have_class("active")
        post(context.request, "/api/demo/simulation", action="start", **initial)
        expect(hud).to_contain_text("RESUMED")
        post(context.request, "/api/demo/simulation", action="configure", **{**initial, "speed": 2})
        expect(hud).to_have_text("2× >>")
        expect(hud).not_to_have_class("active", timeout=6500)

        post(context.request, "/api/demo/simulation", action="reset", **initial)
        expect(hud).to_have_text("PAUSED")
        panel = screen.locator("#demo-controller")
        panel.locator("summary").click()
        panel.locator('[data-key="1"]').click()
        expect(screen.locator(".grim-reaper")).to_be_visible()
        search.fill("死神")
        search.press("Enter")
        expect(details).to_contain_text("死神")
        panel.locator('[data-key="3"]').click()
        expect(screen.locator("#controller-state")).to_contain_text(re.compile(r"目標 S\d+"))
        expect(screen.locator(".reaper-target").first).to_be_visible()
        expect(details).to_contain_text("死神")
        expect(screen.locator("#case-hint")).to_contain_text("死神目標", timeout=12000)
        panel.locator('[data-key="5"]').click()
        expect(screen.locator("#controller-state")).to_contain_text("目標追蹤")
        panel.locator('[data-key="7"]').click()
        expect(screen.locator("#controller-state")).to_contain_text("自動巡遊")
        post(context.request, "/api/demo/load", scenario="routine")
        expect(details).to_be_hidden()
        caller = playwright.request.new_context()
        caller.get(BASE + "/api/state/patient")
        victim = post(caller, "/api/patient/register", symptoms="資源預留驗證", location="A")
        emergency = post(caller, "/api/patient/help")
        case = context.request.get(BASE + "/api/state/dashboard").json()
        path = f"/api/staff/task/{emergency['id']}"
        assignment = dict(role=emergency["nurse"], lease=emergency["lease"], instance=case["instance"])
        post(context.request, path, action="accept", **assignment)
        wait_for_task(context.request, emergency, "arrival_ready")
        post(context.request, path, action="arrive", **assignment)
        post(context.request, path, action="complete", level=1, **assignment)
        reserved = screen.locator('[data-care-slot="ER01"][data-status="reserved"]')
        expect(reserved).to_be_visible()
        search.fill(victim["code"])
        search.press("Enter")
        expect(details).to_contain_text("ER01 已預留")
        expect(reserved).to_have_class(re.compile(r"\bcase-highlight\b"))
        assert not errors, errors
    print("Chromium：人物追蹤、事件入口、視角、重連、重設、搶占、資源預留、HUD 與死神目標通過")


if __name__ == "__main__":
    main()
