"""Check the live presentation, operator and audience workflows in Chromium."""
import os
import re

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, staff_page


def main():
    options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
    with sync_playwright() as playwright, playwright.chromium.launch(**options) as browser:
        operator = browser.new_context(viewport={"width": 1440, "height": 960})
        audience = browser.new_context(viewport={"width": 390, "height": 844}, is_mobile=True, has_touch=True)
        staff_page(operator)
        page = operator.new_page()
        watcher = audience.new_page()
        errors = []
        for screen in (page, watcher):
            screen.on("pageerror", lambda error: errors.append(str(error)))
            screen.add_init_script("""window.WebSocket = class extends window.WebSocket {
                constructor(...args) { super(...args); window.dashboardSocket = this; }
            };""")
            screen.goto(BASE + "/dashboard")
            expect(screen.locator("#transport")).to_have_text("WebSocket 已連線")

        panel = page.locator("#presentation")
        select = panel.get_by_label("目前階段")
        reset = panel.get_by_role("button", name="初始化／Reset Presentation")
        start = panel.get_by_role("button", name="開始／繼續")
        def assert_hidden(screen):
            expect(screen.locator("#reaper-monitor, .grim-reaper")).to_have_count(0)
            expect(screen.locator("#demo-controller")).to_be_hidden()
            expect(screen.get_by_role("main")).not_to_contain_text(re.compile("死神|Reaper Event Monitor|揮刀|虛擬薄膜鍵盤"),
                                                                 use_inner_text=True)
        reset.click()
        expect(select).to_have_value("1")
        assert_hidden(page)
        expect(watcher.locator("#presentation-status")).to_contain_text("Prepare")
        for stage in range(1, 9):
            if stage > 1:
                select.select_option(str(stage))
                expect(panel.locator("#presentation-focus")).not_to_have_text("")
                expect(select).to_have_value(str(stage))
            page.keyboard.press("Numpad1")
            assert_hidden(page)

        expect(select.locator('option[value="9"]')).to_have_text("9・硬體互動展示")
        select.select_option("9")
        expect(panel.locator("#presentation-focus")).to_contain_text("GPIO")
        assert_hidden(page)
        assert_hidden(watcher)
        # Reinitialize for a small, reproducible set of eligible patients during the hit.
        reset.click()
        expect(select).to_have_value("1")
        select.select_option("9")
        expect(panel.locator("#presentation-focus")).to_contain_text("GPIO")
        start.click()
        expect(panel.locator("#presentation-status")).to_contain_text("Run")
        page.keyboard.press("Numpad1")
        monitor = page.locator("#reaper-monitor")
        reaper = page.locator(".grim-reaper")
        expect(reaper).to_be_visible()
        expect(monitor).to_contain_text("死神已召喚")
        expect(watcher.locator("#reaper-monitor")).to_be_visible()
        expect(page.locator("#demo-controller")).to_be_hidden()
        page.keyboard.press("Numpad7")
        expect(reaper).to_have_attribute("data-mode", "patrol")
        page.keyboard.press("ArrowRight")
        expect(reaper).to_have_attribute("data-mode", "manual")
        page.keyboard.press("Numpad5")
        expect(reaper).to_have_attribute("data-mode", "tracking")
        page.wait_for_function("""() => {
            const actor = document.querySelector('[data-patient].reaper-target[data-stage="consulting"]');
            const reaper = document.querySelector(".grim-reaper");
            if (!actor || !reaper) return false;
            return Math.hypot((parseFloat(reaper.style.left) - parseFloat(actor.style.left)) * 1.6,
                              parseFloat(reaper.style.top) - parseFloat(actor.style.top)) < 9.5;
        }""", timeout=35000)
        page.keyboard.press("KeyA")
        expect(monitor).to_contain_text(re.compile(r"命中 S\d+｜緊急評估任務 #\d+"), timeout=9000)
        snapshot = operator.request.get(BASE + "/api/state/dashboard").json()
        log_hit = next(event for event in snapshot["reaper_monitor"]["events"] if event["kind"] == "hit")
        assert any(task["id"] == log_hit["task_id"] and task["patient_id"] == log_hit["patient_id"]
                   and task["source"] == "reaper" for task in snapshot["tasks"])
        panel.get_by_role("button", name="暫停", exact=True).click()
        expect(panel.locator("#presentation-status")).to_contain_text("Prepare")
        panel.get_by_label("模擬速度").select_option("2")
        page.keyboard.press("Numpad9")
        expect(reaper).to_have_count(0)
        expect(monitor).to_contain_text("死神已隱藏")
        page.reload()
        expect(monitor).to_contain_text("緊急評估任務")
        expect(reaper).to_have_count(0)
        page.evaluate("window.dashboardSocket.close()")
        expect(page.locator("#transport")).to_have_text("WebSocket 重連中")
        expect(page.locator("#transport")).to_have_text("WebSocket 已連線")
        expect(monitor).to_contain_text("緊急評估任務")

        select.select_option("10")
        qr = page.get_by_alt_text("開啟病患掛號的 QR Code")
        expect(qr).to_be_visible()
        expect(qr).to_have_js_property("complete", True)
        assert qr.evaluate("img => img.naturalWidth > 0")
        link = page.locator("#presentation-patient-url")
        expect(link).to_have_attribute("href", BASE + "/patient")
        start.click()
        patient = audience.new_page()
        patient.goto(link.get_attribute("href"))
        patient.get_by_label("症狀描述").fill("觀眾手機掛號")
        patient.get_by_label("候診位置").select_option("A")
        patient.get_by_role("button", name="確認掛號").click()
        expect(patient.locator(".case-id")).to_have_text(re.compile(r"P\d+"))
        patient.get_by_role("button", name="緊急求助").click()
        expect(page.locator("#emergency-reports")).to_contain_text("手機")
        reset.click()
        expect(select).to_have_value("1")
        assert_hidden(page)
        assert_hidden(watcher)
        assert not errors, errors
        print("Chromium: Presentation stages, PC Reaper, monitor reload/reconnect, QR, patient SOS and Reset PASS")


if __name__ == "__main__":
    main()
