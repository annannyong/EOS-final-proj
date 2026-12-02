"""Check consultation schedules rendered from the live Core WebSocket feed."""

import os
import re

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, demo_control, staff_page


def post(client, path, **data):
    response = client.post(BASE + path, data=data)
    assert response.ok, response.text()
    return response.json()


def main():
    with sync_playwright() as playwright:
        options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
        with playwright.chromium.launch(**options) as browser:
            context = browser.new_context(viewport={"width": 1440, "height": 1000})
            staff = staff_page(context)
            demo_control(staff, "載入 P07 一般看診")
            client = context.request
            instance = client.get(BASE + "/api/state/dashboard").json()["instance"]
            dashboard = context.new_page()
            errors = []
            dashboard.on("pageerror", lambda error: errors.append(str(error)))
            dashboard.goto(BASE + "/dashboard")
            expect(dashboard.locator("#transport")).to_have_text("WebSocket 已連線")
            dashboard.get_by_role("link", name="診間排程").click()
            section = dashboard.get_by_role("region", name="即時診間排程")
            expect(section.get_by_role("heading", name="共用候診優先佇列")).to_be_in_viewport()
            expect(section.locator("[data-clinic-room]")).to_have_count(4)

            def action(task, step, **fields):
                return post(client, f'/api/staff/task/{task["id"]}', role=task["nurse"],
                            instance=instance, lease=task["lease"], action=step, **fields)

            def new_patient(level):
                phone = playwright.request.new_context()
                phone.get(BASE + "/api/state/patient")
                patient = post(phone, "/api/patient/register", symptoms="診間排程驗收", location="A")
                task = post(client, f'/api/staff/triage/{patient["id"]}/start', role="N01", instance=instance)
                action(task, "complete", level=level)
                return phone, patient

            current = {}
            for doctor in ("D02", "D01", "D03"):
                phone, patient = new_patient(3)
                phone.dispose()
                post(client, f'/api/staff/visit/{patient["id"]}', role=doctor, action="start")
                current[doctor] = patient
            phone, lower = new_patient(4)
            higher_phone, higher = new_patient(3)
            higher_phone.dispose()
            last_phone, last = new_patient(5)
            last_phone.dispose()

            queue = section.locator("#clinic-queue")
            ranked = queue.locator('th[scope="row"]')
            expect(ranked).to_have_text([higher["code"], lower["code"], last["code"]])
            card = section.locator('[data-clinic-room="R2"]')
            expect(card).to_contain_text("診療中")
            expect(card.locator(".clinic-patient")).to_contain_text(current["D02"]["code"])
            expect(card.locator(".clinic-room-details div:last-child")).to_contain_text(higher["code"])
            expect(card.locator(".clinic-room-details dd").first).to_have_text(re.compile(r"^(?!00:00)\d{2}:\d{2}$"))

            task = post(phone, "/api/patient/help")
            expect(queue.locator(f'[data-clinic-patient="{lower["code"]}"]')).to_contain_text("緊急評估・暫緩叫號")
            action(task, "accept")
            action(task, "arrive")
            action(task, "complete", level=1)
            phone.dispose()
            expect(ranked).to_have_text([lower["code"], higher["code"], last["code"]])
            expect(queue.locator("tr").first).to_contain_text("第 1 級")
            expect(queue.locator("tr").first).to_contain_text("R2")
            if os.getenv("ER_SCHEDULE_SCREENSHOT"):
                section.screenshot(path=os.environ["ER_SCHEDULE_SCREENSHOT"])

            post(client, f'/api/staff/visit/{current["D01"]["id"]}', role="D01", action="finish")
            expect(ranked).to_have_text([higher["code"], last["code"]])
            formal = section.locator('[data-clinic-room="R1"] .clinic-patient')
            expect(formal).to_contain_text(lower["code"])
            expect(formal).to_contain_text("正式分配")
            expect(formal).to_contain_text("前往診間")
            expect(formal).to_contain_text("已抵達", timeout=8500)
            expect(dashboard.locator('#floor [data-location="R1"]')).to_contain_text(lower["code"])
            dashboard.set_viewport_size({"width": 390, "height": 844})
            assert dashboard.evaluate("document.documentElement.scrollWidth === innerWidth")
            assert not errors, errors
    print("Chromium: 診間卡片、即時候診順位、評估改序、預計與正式分配，以及大螢幕／窄螢幕版面通過")


if __name__ == "__main__":
    main()
