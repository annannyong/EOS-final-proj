"""Check the projected views against the same live hospital and renderer."""
import os
import re
from playwright.sync_api import expect, sync_playwright
from browser_demo import BASE, staff_page


def main():
    options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
    with sync_playwright() as pw, pw.chromium.launch(**options) as browser:
        context = browser.new_context(viewport={"width": 1440, "height": 900})
        staff_page(context)
        page = context.new_page()
        errors = []
        page.on("pageerror", lambda e: errors.append(str(e)))
        page.on("dialog", lambda d: d.accept())
        page.goto(BASE + "/dashboard?presentation=1")
        expect(page.locator("#transport")).to_have_text("WebSocket 已連線")
        select = page.locator('#presentation-controls [name=stage]')
        select.select_option("4")
        expect(page.locator("#presentation-status")).to_contain_text("Ready")
        expect(page.locator("#nursing-load")).to_have_text("護理師忙碌 9／9")
        expect(page.locator("#routine-tasks")).to_be_visible()

        def snapshot():
            return context.request.get(BASE + "/api/state/dashboard").json()

        before = snapshot()
        for index in range(1, 9):
            page.locator(f'[data-view-id="{index}"]').click()
            expect(page.locator("#tech")).not_to_be_empty()
            expect(page.locator("#floor")).to_be_visible()
            current = snapshot()
            for key in ("instance", "scene", "simulation", "tasks", "trolleys", "beds"):
                assert before[key] == current[key], key
            assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
        for selector in ("#eos", "#views"):
            page.locator(selector + "-toggle").click()
            expect(page.locator(selector)).to_be_hidden()
            page.locator(selector + "-toggle").click()
        page.locator('[data-view-id="4"]').click()
        old = next(t for t in before["tasks"] if t["status"] == "returning")
        cart = page.locator(f'[data-trolley="{old["trolley"]}"]')
        expect(cart).to_have_attribute("data-stage", "returning")
        page.locator("#presentation-play").click()
        page.locator("button[value=bell]").click()
        expect(page.locator("#live-events")).to_contain_text("安全停放")
        expect(cart).to_have_attribute("data-stage", "parked_corridor", timeout=10000)
        bay = next(c for c in snapshot()["trolleys"] if c["id"] == old["trolley"])
        assert bay["task_id"] == old["id"] and bay["location"].startswith("CP")
        expect(page.locator("#case-search input")).to_have_value(old["nurse"])
        expect(page.locator("#live-events")).to_contain_text("恢復", timeout=35000)
        expect(cart).to_have_attribute("data-stage", "returning", timeout=20000)
        select.select_option("5")
        expect(page.locator("#presentation-current")).to_contain_text("Ambulance")
        page.locator("#presentation-play").click()
        page.locator("#presentation-incidents button[value=ambulance]").click()
        expect(page.locator('[data-stage="ambulance_triage"]').first).to_be_visible(timeout=35000)
        reception = next(t for t in snapshot()["tasks"] if t.get("phase") == "ambulance_triage")
        worker = page.locator(f'[data-nurse="{reception["nurse"]}"]')
        expect(worker).to_have_attribute("data-stage", "to_bed", timeout=7000)
        expect(worker).to_have_class(re.compile("shield"))
        transfer = next(t for t in snapshot()["tasks"] if t["patient_id"] == reception["patient_id"])
        assert transfer["nurse"] == reception["nurse"] and transfer["trolley"] == reception["trolley"]
        assert transfer["origin"] == "AMB" and not transfer["from_return"]
        page.locator("#display-mode").click()
        expect(page.locator("#tasks")).to_be_visible()
        expect(page.locator("#timeline")).to_be_visible()
        assert not errors, errors


if __name__ == "__main__":
    main()
