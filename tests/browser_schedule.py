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
            dashboard.goto(BASE + "/dashboard?developer=1")
            expect(dashboard.locator("#transport")).to_have_text("WebSocket 已連線")
            dashboard.get_by_role("link", name="診間排程").click()
            section = dashboard.get_by_role("region", name="即時診間排程")
            expect(section.get_by_role("heading", name="一般診間候診佇列")).to_be_in_viewport()
            expect(section.get_by_role("heading", name="急救等待佇列")).to_be_visible()
            expect(section.get_by_role("heading", name="手術等待佇列")).to_be_visible()
            expect(section.locator("[data-clinic-room]")).to_have_count(6)

            def action(task, step, **fields):
                return post(client, f'/api/staff/task/{task["id"]}', role=task["nurse"],
                            instance=instance, lease=task["lease"], action=step, **fields)

            def new_patient(level):
                phone = playwright.request.new_context()
                phone.get(BASE + "/api/state/patient")
                patient = post(phone, "/api/patient/register", symptoms="診間排程驗收", location="A")
                state = client.get(BASE + "/api/state/dashboard").json()
                nurse = next(member["id"] for member in state["staff"]
                             if member["kind"] == "nurse" and member["status"] == "available")
                task = post(client, f'/api/staff/triage/{patient["id"]}/start', role=nurse, instance=instance)
                expect(dashboard.locator(f'[data-task="{task["id"]}"]')).to_contain_text("檢傷中", timeout=9000)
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
            action(task, "complete", level=2)
            phone.dispose()
            expect(ranked).to_have_text([lower["code"], higher["code"], last["code"]])
            expect(queue.locator("tr").first).to_contain_text("第 2 級")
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

            demo_control(staff, "載入 P07 一般看診")
            expect(ranked).to_have_count(0)
            post(client, "/api/demo/resources", nurses=7, doctors=1, er=1, triage=2, beds=10, trolleys=3)
            simulation = dashboard.locator("#simulation-controls")
            simulation.get_by_label("一般候診 Aging 間隔（秒）").fill("9")
            simulation.get_by_role("button", name="套用 Aging 間隔").click()
            expect(dashboard.locator("#aging-summary")).to_contain_text("每 9 個模擬秒")
            occupant_phone, occupant = new_patient(3)
            occupant_phone.dispose()
            post(client, f'/api/staff/visit/{occupant["id"]}', role="D01", action="start")
            er_phone, _ = new_patient(1)
            er_phone.dispose()
            old_phone, old = new_patient(5)
            old_row = queue.locator(f'[data-clinic-patient="{old["code"]}"]')
            expect(old_row).to_contain_text("↑ 1 級", timeout=12000)
            expect(old_row).to_contain_text("00:09", timeout=2500)
            fresh_phone, fresh = new_patient(3)
            fresh_phone.dispose()
            expect(ranked).to_have_text([fresh["code"], old["code"]])
            expect(old_row).to_contain_text("↑ 2 級", timeout=5500)
            expect(old_row).to_contain_text("第 5 級")
            expect(ranked).to_have_text([old["code"], fresh["code"]])

            urgent_task = post(old_phone, "/api/patient/help")
            action(urgent_task, "accept")
            action(urgent_task, "arrive")
            action(urgent_task, "complete", level=1)
            old_phone.dispose()
            expect(ranked).to_have_text([fresh["code"]])
            rescue = section.locator("#er-queue")
            expect(rescue.locator('th[scope="row"]')).to_have_text([old["code"]])
            expect(rescue).to_contain_text("第 1 級")
            expect(dashboard.locator("#er-shortage")).to_be_visible()
            expect(section.locator("#or-queue")).to_contain_text("目前沒有等待手術的病患")
            expected = client.get(BASE + "/api/state/dashboard").json()["clinic_schedule"]["queues"]["general"][0]
            post(client, f'/api/staff/visit/{occupant["id"]}', role="D01", action="finish")
            expect(section.locator('[data-clinic-room="R1"] .clinic-patient')).to_contain_text(expected["patient"])
            dashboard.set_viewport_size({"width": 390, "height": 844})
            assert dashboard.evaluate("document.documentElement.scrollWidth === innerWidth")
            assert not errors, errors
    print("Chromium: 三種候診表、可設定 Aging、危急重新分流、排程與實際叫號一致，窄螢幕版面通過")


if __name__ == "__main__":
    main()
