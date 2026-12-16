"""Check compact Dashboard controls and the core-backed congestion indicator."""

import os

from playwright.sync_api import expect, sync_playwright
from browser_demo import BASE, staff_page


def main():
    options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
    with sync_playwright() as playwright, playwright.chromium.launch(**options) as browser:
        context = browser.new_context(viewport={"width": 390, "height": 844})
        staff_page(context)
        page = context.new_page()
        errors = []
        page.on("pageerror", lambda error: errors.append(str(error)))
        page.goto(BASE + "/dashboard?developer=1")
        expect(page.locator("#transport")).to_have_text("WebSocket 已連線")
        expect(page.locator("#congestion-led")).to_contain_text("GREEN")
        settings = page.locator("#simulation > summary")
        settings.click()
        expect(page.locator('[name="seed"]')).to_be_hidden()
        expect(page.locator('#simulation-controls [value="start"]')).to_be_hidden()
        settings.click()
        expect(page.locator('#simulation-controls [value="start"]')).to_be_visible()
        scenarios = page.get_by_text("Demo Scenarios", exact=True)
        scenarios.click()
        expect(page.locator('[value="critical"]')).to_be_hidden()
        scenarios.click()
        expect(page.locator('[value="critical"]')).to_be_visible()
        expect(page.locator('[value="congestion"]')).to_be_hidden()
        page.get_by_text("H・擁塞與恢復", exact=True).click()
        page.locator('[name="low_seconds"]').fill("5")
        page.locator('[name="burst_seconds"]').fill("6")
        page.locator('[name="burst_count"]').fill("22")
        page.locator('[value="congestion"]').click()
        expect(page.locator("#simulation-status")).to_contain_text("執行中")
        expect(page.locator("#case-hint")).to_contain_text("H・", timeout=10000)
        expect(page.locator("#congestion-led")).to_contain_text("RED", timeout=22000)
        state = context.request.get(BASE + "/api/state/dashboard").json()
        assert state["congestion"]["state"] == "RED"
        assert page.locator("#congestion-led").get_attribute("data-state") == state["congestion"]["state"]
        page.locator('[name="auto_arrivals"]').select_option("false")
        page.locator('[value="arrivals"]').click()
        page.wait_for_function("""async () => !(await (await fetch('/api/state/dashboard')).json()).simulation.auto_arrivals""")
        assert not errors, errors
    print("Chromium: responsive controls, Scenario H, congestion LED and Drain PASS")


if __name__ == "__main__":
    main()
