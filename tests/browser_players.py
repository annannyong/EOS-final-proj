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
        patient.close()
        board.on("dialog", lambda dialog: dialog.accept())
        board.goto(BASE + "/dashboard?presentation=1")
        board.locator("#presentation-controls [name=stage]").select_option("1")
        expect(board.locator("#presentation-status")).to_contain_text("Ready")
        board.locator('[data-view-id="8"]').click()
        expect(board.locator("#lan-link img")).to_be_visible()
        expect(board.locator("#public-status")).to_be_visible()
        staff.set_viewport_size({"width": 390, "height": 844})
        staff.locator("#role").select_option("D01")
        expect(staff.locator("#identity")).to_contain_text("醫師觀察視角")
        expect(staff.locator("[data-mode], form[data-action=visit]")).to_have_count(0)
        staff.locator("#role").select_option("N03")
        staff.locator("#player-name").fill("小風")
        staff.locator("[data-mode=Assisted]").click()
        expect(board.locator("#players")).to_contain_text("小風 Assisted")
        staff.locator("[data-mode=Manual]").click()
        expect(board.locator("#players")).to_contain_text("小風 Manual")
        for i in [0, 2, 3, 1]:
            staff.locator("#tabs button").nth(i).click()
            if not i:
                expect(staff.locator("#personal-floor .case-highlight").first).to_be_visible()
            assert staff.evaluate("document.documentElement.scrollWidth <= innerWidth")
        board.locator("#presentation-play").click()
        staff.locator("[data-claim]").first.click(timeout=16000)
        expect(staff.locator("#content")).to_contain_text("自主領單")
        expect(board.locator("#signals")).to_contain_text("自主領單")
        staff.locator("[data-confirm]").first.click(timeout=16000)
        expect(staff.locator("#journal")).to_contain_text("自主領單")
        staff.locator("[data-mode=Auto]").click()
        expect(board.locator("#players")).not_to_contain_text("小風")
        board.locator("[data-access=guests]").click()
        guest = browser.new_page(viewport={"width": 375, "height": 740})
        guest.on("pageerror", lambda e: errors.append(str(e)))
        guest.goto(BASE + "/staff")
        guest.locator("#join-guest").click()
        guest.locator("[data-mode=Assisted]").click()
        expect(guest.locator("#identity")).to_contain_text("由你操作")
        expect(guest.locator("#role option[value=D01]")).to_have_count(0)
        expect(staff.locator("#identity")).to_contain_text("已被接管")
        guest.context.set_offline(True)
        guest.close()
        expect(staff.locator("[data-mode=Manual]")).to_be_visible(timeout=23000)
        board.locator("[data-access=guests]").click()
        board.locator("[data-access=registration]").click()
        fresh = browser.new_page()
        fresh.goto(BASE + "/patient")
        expect(fresh.locator("#content")).to_contain_text("暫停掛號")
        board.locator("[data-access=registration]").click()
        expect(fresh.locator("#registration")).to_be_visible()
        assert not errors, errors


if __name__ == "__main__":
    main()
