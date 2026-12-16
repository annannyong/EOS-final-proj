"""Verify that a phone registration and help request use the live simulation clock."""

import os

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, demo_control, staff_page
from browser_simulation import WALKING, coordinates, register


def main():
    with sync_playwright() as playwright:
        options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
        with playwright.chromium.launch(**options) as browser:
            staff_context = browser.new_context(viewport={"width": 1440, "height": 1024})
            staff = staff_page(staff_context)
            demo_control(staff, "載入 P07 一般看診")
            dashboard = staff_context.new_page()
            errors = []
            dashboard.on("pageerror", lambda error: errors.append(str(error)))
            dashboard.goto(BASE + "/dashboard?developer=1")
            controls = dashboard.locator("#simulation-controls")
            expect(controls).to_be_visible()
            controls.get_by_label("初始病患").fill("10")
            controls.get_by_label("到院間隔（秒）").fill("30")
            controls.get_by_label("模擬速度").select_option("1")
            controls.get_by_role("button", name="開始", exact=True).click()
            expect(dashboard.locator("#simulation-status")).to_contain_text("執行中")

            phone = register(browser)
            expect(phone.locator(".case-id")).to_have_text("P07")
            stats = dashboard.locator("#metrics .metric")
            expect(stats.filter(has_text="系統產生病患")).to_contain_text("10")
            expect(stats.filter(has_text="手機掛號病患")).to_contain_text("1")

            phone.get_by_role("button", name="緊急求助").click()
            expect(phone.get_by_text("護理師已接單，正在前往")).to_be_visible(timeout=8000)
            state = phone.context.request.get(BASE + "/api/state/patient").json()
            assert state["task"]["source"] == "mobile" and state["task"]["auto_managed"]
            nurse = dashboard.locator(f'[data-nurse="{state["task"]["nurse"]}"]')
            patient = dashboard.locator('[data-patient="P07"]')
            expect(nurse).to_have_class(WALKING)
            assert not patient.evaluate("actor => actor.classList.contains('simulated')")
            controls.get_by_role("button", name="暫停", exact=True).evaluate("button => button.click()")
            expect(dashboard.locator("#simulation-status")).to_contain_text("已暫停")
            expect(nurse).not_to_have_class(WALKING)
            expected = coordinates(nurse), coordinates(patient)
            dashboard.wait_for_timeout(700)
            assert (coordinates(nurse), coordinates(patient)) == expected
            expect(phone.get_by_text("護理師已接單，正在前往")).to_be_visible()

            controls.get_by_role("button", name="開始", exact=True).click()
            expect(nurse).to_have_class(WALKING)
            expect(phone.get_by_text("醫護已抵達，正在評估")).to_be_visible(timeout=10000)
            expect(phone.get_by_text("護理師已完成評估")).to_be_visible(timeout=8000)
            expect(phone.locator(".case-id")).to_have_text("P07")
            assert not errors, errors
    print("Chromium: P/S 分開統計，P07 手機求助自動接單與步行，暫停定格，恢復後完成評估")


if __name__ == "__main__":
    main()
