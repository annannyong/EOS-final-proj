"""Verify ER and OR transfers and clinical handover in a live Chromium session."""

import os
import re

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, demo_control, staff_page, wait_for_task
from browser_simulation import coordinates, register


def main():
    with sync_playwright() as playwright:
        options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
        with playwright.chromium.launch(**options) as browser:
            context = browser.new_context(viewport={"width": 1440, "height": 1024})
            staff = staff_page(context)
            demo_control(staff, "載入 P07 一般看診")
            dashboard = context.new_page()
            errors = []
            dashboard.on("pageerror", lambda error: errors.append(str(error)))
            dashboard.goto(BASE + "/dashboard")
            expect(dashboard.locator("#transport")).to_have_text("WebSocket 已連線")
            expect(dashboard.locator('[data-clinic-room="ER02"]')).to_be_visible()
            expect(dashboard.locator("#ancillary-schedule")).to_contain_text("TR02")
            expect(dashboard.locator('[data-nurse="N07"]')).to_be_visible()

            phone = register(browser)
            expect(phone.locator(".case-id")).to_have_text("P07")
            staff.locator("#role").select_option("N01")
            staff.get_by_text("P07｜候診區 A").click()
            staff.get_by_role("button", name="開始檢傷").click()
            staff.locator('select[name="level"]').select_option("1")
            staff.get_by_role("button", name="完成檢傷").click()
            expect(phone.get_by_text("急救床已預留", exact=True).first).to_be_visible()
            instance = context.request.get(BASE + "/api/state/dashboard").json()["instance"]

            def find_task(kind, location=None):
                state = context.request.get(BASE + "/api/state/dashboard").json()
                return next(task for task in state["tasks"] if task["kind"] == kind and
                            task["patient"] == "P07" and task["status"] == "assigned" and
                            (location is None or task["location"] == location))

            def action(task, step):
                if step == "arrive":
                    wait_for_task(context.request, task, "arrival_ready")
                response = context.request.post(BASE + f'/api/staff/task/{task["id"]}', data={
                    "role": task["nurse"], "instance": instance, "lease": task["lease"], "action": step,
                })
                assert response.ok, response.text()

            def transfer(destination, moving):
                task = find_task("transport")
                assert task["destination"] == destination, task
                staff.locator("#role").select_option(task["nurse"])
                staff.get_by_role("button", name="接單並前往").click()
                cart = dashboard.locator(f'[data-trolley="{task["trolley"]}"]')
                expect(cart).to_have_attribute("data-stage", "to_patient", timeout=15000)
                expect(cart).to_have_attribute("data-stage", "awaiting_pickup", timeout=15000)
                staff.get_by_role("button", name="已接到病患").click()
                expect(phone.get_by_text(moving, exact=True).first).to_be_visible()
                expect(cart).to_have_class(re.compile(r"\bloaded\b"))
                expect(cart).to_have_attribute("data-stage", "to_bed")
                start = coordinates(cart)
                dashboard.reload(wait_until="domcontentloaded")
                expect(cart).to_have_class(re.compile(r"\bloaded\b"))
                expect(cart).to_have_attribute("data-stage", "awaiting_delivery", timeout=9000)
                assert coordinates(cart) != start
                expect(cart).to_contain_text("P07")
                staff.get_by_role("button", name="確認送達").click()
                expect(cart).to_have_attribute("data-stage", "returning")
                expect(dashboard.locator('[data-patient="P07"]')).to_have_attribute("data-pose", "lying")

            def treatment(location, doctor, name, outcome):
                support = find_task("support", location)
                action(support, "accept")
                action(support, "arrive")
                staff.locator("#role").select_option(doctor)
                staff.get_by_role("button", name=f"開始{name}").click()
                expect(dashboard.locator(f'[data-clinic-room="{location}"]')).to_contain_text(f"{name}中")
                staff.locator('select[name="outcome"]').select_option(outcome)
                if outcome == "surgery":
                    staff.get_by_label("手術緊急程度").select_option("1")
                staff.get_by_role("button", name=f"完成{name}").click()

            transfer("ER01", "轉送急救室")
            treatment("ER01", "D04", "急救", "surgery")
            transfer("OR01", "轉送手術室")
            treatment("OR01", "D06", "手術", "bed")
            expect(dashboard.locator("#emergency-reports")).to_contain_text("轉送 OR")
            expect(dashboard.locator("#emergency-reports")).to_contain_text("手術")
            with dashboard.expect_download() as download_info:
                dashboard.get_by_role("button", name="匯出 CSV").click()
            report = download_info.value.path().read_text(encoding="utf-8-sig")
            assert "急救床" in report and "真實經過時間" in report
            assert not errors, errors

    print("Chromium：手機檢傷、ER／OR 交接、推床實際移動、重整恢復、床旁確認、醫師手機與 CSV 通過")


if __name__ == "__main__":
    main()
