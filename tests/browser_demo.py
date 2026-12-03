"""Run against an ER_DEMO=1 server on an isolated test instance (resets demo state)."""

import os
from time import monotonic, sleep

from playwright.sync_api import expect, sync_playwright

BASE = os.getenv("ER_TEST_URL", "http://127.0.0.1:3000")


def wait_for_task(client, task, field, timeout=15):
    deadline = monotonic() + timeout
    while monotonic() < deadline:
        state = client.get(BASE + "/api/state/dashboard").json()
        if any(item["id"] == task["id"] and item.get(field) for item in state["tasks"]):
            return
        sleep(.12)
    raise AssertionError(f"Task {task['id']} did not reach {field}")


def staff_page(context):
    page = context.new_page()
    page.goto(BASE + "/staff")
    page.get_by_label("帳號").fill("er")
    page.get_by_label("密碼").fill("er-demo")
    page.get_by_role("button", name="登入", exact=True).click()
    expect(page.locator("#role")).to_be_visible()
    return page


def demo_control(staff, name):
    panel = staff.locator("#demo")
    if not panel.evaluate("(element) => element.open"):
        panel.get_by_text("展示控制").click()
    panel.get_by_role("button", name=name).click()


def claim(page, code):
    page.goto(BASE + "/patient")
    page.get_by_role("button", name=f"開啟 {code}").click()
    expect(page.locator(".case-id")).to_have_text(code)


def main():
    with sync_playwright() as playwright:
        options = {}
        if os.getenv("ER_CHROMIUM"):
            options["executable_path"] = os.environ["ER_CHROMIUM"]
        browser = playwright.chromium.launch(**options)
        desktop = browser.new_context(viewport={"width": 1440, "height": 980})
        phone = lambda: browser.new_context(viewport={"width": 390, "height": 844}, is_mobile=True,
                                            has_touch=True, device_scale_factor=2)
        dash = desktop.new_page()
        nurse = staff_page(phone())
        doctor = staff_page(phone())
        doctor.locator("#role").select_option("D02")
        demo_control(nurse, "載入 P08 看診與求助")
        patient = phone().new_page()
        claim(patient, "P08")
        dash.goto(BASE + "/dashboard")
        errors = []
        for page in [dash, nurse, doctor, patient]:
            page.on("pageerror", lambda error: errors.append(str(error)))
        status = dash.locator("#nurse-status")
        room = dash.locator('[data-location="R2"]')
        expect(status).to_contain_text("可派工")
        expect(room).to_contain_text("D02 正在診療 P08")
        expect(dash.locator(".bed")).to_have_count(10)
        walk_ms = dash.locator("#walk-speed").evaluate(
            "element => 1000 * Number(element.textContent.match(/[0-9]+/)[0])"
        )
        expect(patient.locator("body")).not_to_contain_text("切換角色")
        patient.reload()
        expect(patient.locator(".case-id")).to_have_text("P08")
        patient.get_by_role("button", name="緊急求助").click()
        expect(room).to_contain_text("P08 求助")
        response = nurse.context.request.get(BASE + "/api/state/dashboard").json()
        responder = next(t["nurse"] for t in response["tasks"] if t["kind"] == "aid" and t["patient"] == "P08")
        nurse.locator("#role").select_option(responder)
        worker = dash.locator(f'[data-nurse="{responder}"]')
        expect(nurse.get_by_role("heading", name="P08｜診療室 2｜緊急評估")).to_be_visible()
        expect(worker).to_have_attribute("data-stage", "assigned")
        sleep(10.1)
        expect(worker).to_have_attribute("data-stage", "assigned")
        expect(nurse.get_by_role("button", name="已抵達")).to_have_count(0)
        nurse.get_by_role("button", name="接單並出發").click()
        expect(status).to_have_text(f"{responder} 前往診療室 2")
        started = monotonic()
        # An unrelated registration updates the full dashboard without restarting The responder's route.
        other = phone().new_page()
        other.goto(BASE + "/patient")
        other.get_by_label("症狀描述").fill("臨時展示案件")
        other.get_by_label("候診位置").select_option("A")
        other.get_by_role("button", name="確認掛號").click()
        expect(other.locator(".case-id")).to_have_text("P09")
        expect(patient.get_by_text("護理師已接單，正在前往")).to_be_visible()
        expect(status).to_contain_text("等待醫護確認抵達", timeout=walk_ms + 1500)
        assert monotonic() - started < walk_ms / 1000 + 1.5, "The responder's route restarted after an unrelated update"
        dash.reload()
        expect(worker).to_have_attribute("data-stage", "at_door")
        expect(dash.locator("#tasks")).to_contain_text("等待醫護確認抵達")
        if os.getenv("ER_SCREENSHOT"):
            dash.screenshot(path=os.environ["ER_SCREENSHOT"])
        sleep(10.1)
        expect(worker).to_have_attribute("data-stage", "at_door")
        expect(patient.get_by_text("護理師已接單，正在前往")).to_be_visible()
        nurse.get_by_role("button", name="已抵達").click()
        expect(status).to_have_text(f"{responder} 正在評估 P08")
        expect(patient.get_by_text("醫護已抵達，正在評估")).to_be_visible()
        nurse.get_by_role("button", name="完成評估").click()
        expect(status).to_contain_text("返回護理站")
        expect(room).not_to_contain_text("P08 求助")
        expect(room).to_contain_text("D02 正在診療 P08")
        expect(status).to_contain_text("可派工", timeout=walk_ms + 2000)

        demo_control(nurse, "模擬候診區 A 按鈴")
        expect(dash.locator('[data-location="A"]')).to_contain_text("現場求助")
        response = nurse.context.request.get(BASE + "/api/state/dashboard").json()
        responder = next(t["nurse"] for t in response["tasks"] if t["kind"] == "site")
        nurse.locator("#role").select_option(responder)
        worker = dash.locator(f'[data-nurse="{responder}"]')
        expect(nurse.get_by_role("heading", name="候診區 A｜現場求助")).to_be_visible()
        nurse.get_by_role("button", name="接單並出發").click()
        expect(status).to_have_text(f"{responder} 前往候診區 A")
        early = monotonic()
        nurse.get_by_role("button", name="已抵達").click()
        expect(worker).to_have_attribute("data-stage", "arrived", timeout=2400)
        assert monotonic() - early < 2.8, "Early arrival did not interrupt the route"
        nurse.get_by_label("現場病患").select_option(label="P06｜候診中")
        nurse.get_by_role("button", name="確認病患").click()
        expect(status).to_have_text(f"{responder} 正在評估 P06")
        doctor.get_by_role("button", name="完成看診").click()
        expect(room).to_contain_text("D02｜可用")
        expect(status).to_have_text(f"{responder} 正在評估 P06")
        nurse.get_by_role("button", name="完成評估").click()

        demo_control(nurse, "載入 P07 一般看診")
        routine = phone().new_page()
        routine.goto(BASE + "/patient")
        routine.get_by_label("症狀描述").fill("頭暈")
        routine.get_by_label("候診位置").select_option("A")
        routine.get_by_role("button", name="確認掛號").click()
        expect(routine.locator(".case-id")).to_have_text("P07")
        nurse.locator("#role").select_option("N01")
        nurse.get_by_text("P07｜候診區 A").click()
        nurse.get_by_role("button", name="開始檢傷").click()
        nurse.get_by_role("button", name="完成檢傷").click()
        expect(routine.get_by_text("請至診療室 2", exact=False)).to_be_visible()
        expect(room).to_contain_text("等待 P07 到達")
        doctor.get_by_role("button", name="開始看診").click()
        expect(room).to_contain_text("D02 正在診療 P07")
        doctor.get_by_role("button", name="完成看診").click()
        expect(routine.get_by_role("button", name="開始新掛號")).to_be_visible()
        if errors:
            raise AssertionError(errors)
        print("Chromium: P08 兩段各停留 10 秒、重新整理、提早抵達、實際畫面同步、P06 關聯與 P07 看診完成")
        browser.close()


if __name__ == "__main__":
    main()
