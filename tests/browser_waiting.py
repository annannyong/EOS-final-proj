"""Verify seated arrival, triage walking and independent trolley custody in Chromium."""
import os

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, staff_page, wait_for_task
from browser_schedule import post
from browser_simulation import coordinates


def main():
    options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
    with sync_playwright() as playwright, playwright.chromium.launch(**options) as browser:
        context = browser.new_context(viewport={"width": 1440, "height": 1000})
        staff_page(context)
        client = context.request
        post(client, "/api/demo/load", scenario="routine")
        post(client, "/api/demo/resources", nurses=9, doctors=1, er=2, triage=2, beds=10, trolleys=10)
        post(client, "/api/demo/care/settings", round_interval=180, round_min=1, round_max=1,
             observation_min=60, observation_max=120, postoperative_min=90, postoperative_max=180,
             abnormal_rate=0, surgery_rate=0)
        screen = context.new_page()
        screen.add_init_script("""window.WebSocket = class extends window.WebSocket {
            constructor(...args) { super(...args); window.dashboardSocket = this; }
        }""")
        errors = []
        screen.on("pageerror", lambda error: errors.append(str(error)))
        screen.goto(BASE + "/dashboard")
        expect(screen.locator("#transport")).to_have_text("WebSocket 已連線")
        expect(screen.locator("#waiting-bays [data-waiting-bay]")).to_have_count(10)
        expect(screen.locator("[data-trolley]")).to_have_count(10)
        post(client, "/api/demo/resources", nurses=9, doctors=1, er=2, triage=2, beds=10, trolleys=1)
        disabled = screen.locator('[data-trolley="T10"]')
        expect(disabled).to_be_hidden()
        assert disabled.evaluate("el => getComputedStyle(el).display") == "none"

        def state():
            return client.get(BASE + "/api/state/dashboard").json()

        def register():
            phone = playwright.request.new_context()
            phone.get(BASE + "/api/state/patient")
            return phone, post(phone, "/api/patient/register", symptoms="候診分流驗收", location="A")

        def call(case):
            return post(client, f"/api/staff/triage/{case['id']}/start", role="N01", instance=state()["instance"])

        def action(task, step, **fields):
            return post(client, f"/api/staff/task/{task['id']}", role=task["nurse"],
                        lease=task["lease"], instance=state()["instance"], action=step, **fields)

        _, first = register()
        first_task = call(first)
        expect(screen.locator(f'[data-task="{first_task["id"]}"]')).to_contain_text("檢傷中", timeout=9000)
        action(first_task, "complete", level=3, needs_bed=True)
        walker = screen.locator(f'[data-patient="{first["code"]}"]')
        expect(walker).to_have_attribute("data-stage", "called")
        expect(walker).to_have_attribute("data-pose", "standing")
        expect(walker).not_to_contain_text("需床")
        expect(walker).not_to_contain_text("等推床")
        expect(screen.locator(".trolley.loaded")).to_have_count(0)
        screen.wait_for_function("""code => {
            const actor = document.querySelector(`[data-patient="${code}"]`);
            return Math.abs(parseFloat(actor.style.left) - 32) < .05 &&
              Math.abs(parseFloat(actor.style.top) - 42) < .05;
        }""", arg=first["code"], timeout=9000)
        post(client, f"/api/staff/visit/{first['id']}", role="D01", action="start")

        phone, case = register()
        visitor = screen.locator(f'[data-patient="{case["code"]}"]')
        expect(visitor).to_have_attribute("data-pose", "standing")
        starting_point = coordinates(visitor)
        screen.wait_for_function("""([id, start]) => {
            const actor = document.querySelector(`[data-patient="${id}"]`);
            return actor.classList.contains("walking") && Math.abs(parseFloat(actor.style.top) - start) > 2;
        }""", arg=[case["code"], starting_point[1]], timeout=5000)
        expect(visitor).to_have_attribute("data-pose", "sitting", timeout=9000)
        seated = coordinates(visitor)
        triage = call(case)
        expect(visitor).to_have_attribute("data-pose", "standing")
        assert coordinates(visitor) != seated or visitor.evaluate("el => el.classList.contains('walking')")
        expect(screen.locator(f'[data-task="{triage["id"]}"]')).to_contain_text("檢傷中", timeout=9000)
        triage_point = coordinates(visitor)
        action(triage, "complete", level=3, needs_stretcher=True)
        task = next(t for t in state()["tasks"] if t["patient_id"] == case["id"] and t["kind"] == "transport")
        cart = screen.locator(f'[data-trolley="{task["trolley"]}"]')
        action(task, "accept")
        expect(screen.locator(f'[data-nurse="{task["nurse"]}"]')).to_have_attribute("data-stage", "fetch_cart")
        expect(cart).to_have_attribute("data-stage", "reserved")
        expect(visitor).to_be_visible()
        assert coordinates(visitor) == triage_point
        expect(cart).to_have_attribute("data-stage", "awaiting_pickup", timeout=16000)
        assert coordinates(visitor) == triage_point
        wait_for_task(client, task, "pickup_ready")
        action(task, "pickup")
        expect(cart).to_have_attribute("data-pose", "lying")
        expect(cart).to_have_attribute("data-stage", "to_bed")
        origin = coordinates(cart)
        screen.wait_for_function("""([id, start]) => {
            const cart = document.querySelector(`[data-trolley="${id}"]`);
            return cart.dataset.stage === "to_bed" && Math.abs(parseFloat(cart.style.left) - start) > 2;
        }""", arg=[task["trolley"], origin[0]], timeout=8000)
        expect(cart).to_have_attribute("data-stage", "awaiting_delivery", timeout=9000)
        wait_for_task(client, task, "delivery_ready")
        action(task, "deliver")
        expect(cart).to_have_attribute("data-stage", "occupied_waiting")
        expect(cart).to_have_attribute("data-rider", case["code"])
        expect(visitor).to_be_hidden()
        assert visitor.evaluate("el => getComputedStyle(el).display") == "none"
        expect(screen.locator('[data-waiting-bay="W01"]')).to_contain_text("占用")
        assert phone.get(BASE + "/api/state/patient").json()["patient"]["trolley"] == task["trolley"]
        parked = coordinates(cart)
        screen.reload()
        expect(cart).to_have_attribute("data-stage", "occupied_waiting")
        screen.evaluate("window.dashboardSocket.close()")
        expect(screen.locator("#transport")).to_have_text("WebSocket 重連中")
        expect(screen.locator("#transport")).to_have_text("WebSocket 已連線")
        expect(cart).to_have_attribute("data-pose", "lying")
        assert coordinates(cart) == parked
        post(client, "/api/demo/simulation", action="reset", seed=43, initial=5, interval=30, speed=1)
        post(client, "/api/demo/simulation", action="start")
        post(client, "/api/demo/simulation", action="pause")
        expect(cart).to_have_attribute("data-stage", "occupied_waiting")
        assert coordinates(cart) == parked

        _, overflow = register()
        overflow_triage = call(overflow)
        expect(screen.locator(f'[data-task="{overflow_triage["id"]}"]')).to_contain_text("檢傷中", timeout=9000)
        waiting = screen.locator(f'[data-patient="{overflow["code"]}"]')
        waiting_point = coordinates(waiting)
        action(overflow_triage, "complete", level=3, needs_stretcher=True)
        expect(waiting).to_contain_text("等推床")
        assert coordinates(waiting) == waiting_point
        blocked = next(p for p in state()["patients"] if p["id"] == overflow["id"])
        assert blocked["location"] == overflow_triage["location"] and blocked["waiting_for_stretcher"] == "trolley"

        post(client, f"/api/staff/visit/{first['id']}", role="D01", action="finish", outcome="leave")
        next_leg = next(t for t in state()["tasks"] if t["patient_id"] == case["id"] and t["status"] == "assigned")
        assert next_leg["reuse_trolley"] and next_leg["trolley"] == task["trolley"]
        action(next_leg, "accept")
        wait_for_task(client, next_leg, "pickup_ready")
        action(next_leg, "pickup")
        expect(cart).to_have_attribute("data-stage", "to_bed")
        screen.reload(wait_until="domcontentloaded")
        expect(cart).to_have_attribute("data-stage", "to_bed")
        expect(cart).to_have_attribute("data-rider", case["code"])
        expect(visitor).to_be_hidden()
        screen.evaluate("window.dashboardSocket.close()")
        expect(screen.locator("#transport")).to_have_text("WebSocket 重連中")
        expect(screen.locator("#transport")).to_have_text("WebSocket 已連線")
        expect(cart).to_have_attribute("data-rider", case["code"])
        wait_for_task(client, next_leg, "delivery_ready")
        action(next_leg, "deliver")
        expect(cart).to_have_attribute("data-stage", "occupied_consultation")
        if os.getenv("ER_WAITING_SCREENSHOT"):
            screen.screenshot(path=os.environ["ER_WAITING_SCREENSHOT"])
        assert not errors, errors
    print("Chromium：留觀病患步行、臥床病患原位等待推床、W01 占用、推床用完、保留原車、移動中重整與重連通過")


if __name__ == "__main__":
    main()
