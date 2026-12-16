"""Independent player sessions, nickname resolution and notification replay."""
import os
from playwright.sync_api import expect, sync_playwright
from browser_demo import BASE, staff_page


def main():
    options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
    with sync_playwright() as pw, pw.chromium.launch(**options) as browser:
        errors = []
        context = browser.new_context()
        staff = staff_page(context)
        board = context.new_page()
        patient = browser.new_page(viewport={"width": 390, "height": 844}, is_mobile=True, has_touch=True)
        for p in (patient, board, staff):
            p.on("pageerror", lambda e: errors.append(str(e)))
        board.goto(BASE + "/dashboard")
        patient.goto(BASE + "/patient")
        patient.get_by_label("角色暱稱").fill("晨星")
        patient.get_by_label("症狀描述").fill("虛構測試")
        patient.get_by_label("候診位置").select_option("A")
        patient.get_by_text("確認掛號").click()
        expect(patient.locator("#floor [data-patient].case-highlight")).to_have_count(1)
        for i in [1, 2, 3, 0]:
            patient.locator("#tabs button").nth(i).click()
            assert patient.evaluate("document.documentElement.scrollWidth <= innerWidth")
        case = patient.request.get(BASE + "/api/state/patient").json()
        code = case["patient"]["code"]
        for query in ("晨星", str(case["patient"]["id"]), code):
            board.locator("#case-search input").fill(query)
            board.locator("#case-search button").first.click()
            expect(board.locator("#case-details")).to_contain_text("晨星")
        patient.get_by_role("button", name="緊急求助 SOS").click()
        expect(patient.locator("#help-progress")).to_contain_text("RPi 已收件")
        task = patient.request.get(BASE + "/api/state/patient").json()["task"]
        staff.locator("#role").select_option(task["nurse"])
        expect(staff.locator("#content")).to_contain_text(code)
        expect(board.locator("#tasks")).to_contain_text(code)
        for action in ("accept", "arrive", "complete"):
            result = context.request.post(BASE + f"/api/staff/task/{task['id']}", data=dict(
                instance=case["instance"], role=task["nurse"], lease=task["lease"], action=action, level=3))
            assert result.ok, result.text()
        for p in (patient, board):
            expect(p.locator(".call-toast")).to_contain_text("晨星")
        patient.reload()
        expect(patient.locator(".case-id")).to_have_text(code)
        expect(patient.locator(".call-toast")).to_be_hidden()
        assert not errors, errors


if __name__ == "__main__":
    main()
