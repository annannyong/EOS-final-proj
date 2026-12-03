"""Exercise observation care using a real browser, C Core and WebSocket feed."""
import os
import re

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, demo_control, staff_page
from browser_simulation import register
from browser_schedule import post


def main():
    options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
    walking = re.compile(r"\bwalking\b")
    with sync_playwright() as playwright, playwright.chromium.launch(**options) as browser:
        context = browser.new_context(viewport={"width": 1440, "height": 1000})
        staff = staff_page(context)
        demo_control(staff, "載入 P07 推床展示")
        dashboard = context.new_page()
        errors = []
        for page in (staff, dashboard):
            page.on("pageerror", lambda error: errors.append(str(error)))
        dashboard.goto(BASE + "/dashboard")
        expect(dashboard.locator("#transport")).to_have_text("WebSocket 已連線")
        expect(dashboard.locator("[data-nurse]")).to_have_count(9)
        expect(dashboard.locator("[data-trolley]")).to_have_count(10)
        post(context.request, "/api/demo/care/settings", round_interval=1, round_min=1, round_max=1,
             observation_min=60, observation_max=60, postoperative_min=90, postoperative_max=90,
             abnormal_rate=0, surgery_rate=0)
        phone = register(browser)
        phone.on("pageerror", lambda error: errors.append(str(error)))
        expect(phone.locator(".case-id")).to_have_text("P07")
        staff.locator("#role").select_option("N01")
        staff.get_by_text("P07｜候診區 A").click()
        staff.get_by_role("button", name="開始檢傷").click()
        staff.get_by_role("button", name="完成檢傷").click()
        staff.locator("#role").select_option("D02")
        staff.get_by_role("button", name="開始看診").click()
        staff.locator('select[name="outcome"]').select_option("bed")
        staff.get_by_role("button", name="完成看診").click()
        staff.locator("#role").select_option("N03")
        staff.get_by_role("button", name="接單並前往").click()
        staff.get_by_role("button", name="已接到病患").click(timeout=16000)
        staff.get_by_role("button", name="確認送達").click()
        expect(dashboard.locator('[data-patient="P07"]')).to_have_attribute("data-pose", "lying")
        row = dashboard.locator('[data-observation-bed="B01"]')
        expect(row).to_contain_text("D02")
        expect(phone.get_by_text("主責醫師", exact=True).locator("..")).to_contain_text("D02")
        expect(phone.get_by_role("button", name="一般護理求助")).to_be_visible()
        expect(phone.get_by_role("button", name="緊急求助 SOS")).to_be_visible()

        staff.locator("#role").select_option("N09")
        staff.get_by_role("button", name="接單並前往巡房").click()
        nurse = dashboard.locator('[data-nurse="N09"]')
        expect(nurse).to_have_class(walking)
        expect(nurse).not_to_have_class(walking, timeout=9000)
        staff.get_by_role("button", name="抵達病床並開始巡房").click()
        expect(nurse).to_have_attribute("data-stage", "rounding")
        staff.get_by_label("病況評估").select_option("review")
        dashboard.wait_for_timeout(1100)
        staff.get_by_role("button", name="完成巡房").click()
        staff.locator("#role").select_option("D02")
        expect(dashboard.locator('[data-clinic-room="R2"]')).to_contain_text("暫停叫號")
        staff.get_by_role("button", name="接受複診").click()
        doctor = dashboard.locator('[data-doctor="D02"]')
        expect(doctor).to_have_class(walking)
        dashboard.reload(wait_until="domcontentloaded")
        expect(doctor).to_have_class(walking)
        arrived = staff.get_by_role("button", name="抵達病床")
        expect(arrived).to_be_enabled(timeout=12000)
        arrived.click()
        staff.get_by_role("button", name="開始複診").click()
        expect(doctor).to_have_attribute("data-stage", "follow_up")
        staff.get_by_role("button", name="完成複診").click()
        expect(doctor).to_have_attribute("data-stage", "returning")
        expect(dashboard.locator('[data-clinic-room="R2"]')).to_contain_text("可診療", timeout=9000)
        expect(row).to_contain_text("D02")
        assert not errors, errors
    print("Chromium：九位護理師、十張推床、N09 到床巡房、手機主責醫師、D02 複診步行與回診間通過")


if __name__ == "__main__":
    main()
