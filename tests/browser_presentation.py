"""Exercise live scenario guidance and multi-client hardware flow in Chromium."""
import os
import re

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, staff_page


def main():
    options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
    with sync_playwright() as playwright, playwright.chromium.launch(**options) as browser:
        operator = browser.new_context(viewport={"width": 1440, "height": 960})
        audience = browser.new_context(viewport={"width": 390, "height": 844}, is_mobile=True,
                                       has_touch=True, reduced_motion="reduce")
        staff_page(operator)
        page = operator.new_page()
        watcher = audience.new_page()
        errors = []
        confirmations = []

        def accept_reset(dialog):
            confirmations.append(dialog.message)
            dialog.accept()

        page.on("dialog", accept_reset)
        for screen in (page, watcher):
            screen.on("pageerror", lambda error: errors.append(str(error)))
            screen.add_init_script("""window.WebSocket = class extends window.WebSocket {
                constructor(...args) {
                    super(...args);
                    window.dashboardSocket = this;
                    this.addEventListener('message', event => window.dashboardState = JSON.parse(event.data));
                }
            };""")
            screen.goto(BASE + "/dashboard")
            expect(screen.locator("#transport")).to_have_text("WebSocket 已連線")

        panel = page.locator("#presentation")
        select = panel.get_by_label("展示情境")
        replay = panel.get_by_role("button", name="重新展示目前情境")
        reset = panel.get_by_role("button", name="System Reset")
        play = panel.locator("#presentation-play")
        current = panel.locator("#presentation-current")

        def choose(stage, name):
            select.select_option(str(stage))
            expect(current).to_contain_text(name)
            expect(watcher.locator("#presentation-current")).to_have_text(current.text_content())
            expect(panel.locator("#presentation-status")).to_contain_text("Ready")

        def assert_hidden(screen):
            expect(screen.locator("#reaper-monitor, .grim-reaper")).to_have_count(0)
            expect(screen.locator("#demo-controller")).to_be_hidden()
            expect(screen.get_by_role("main")).not_to_contain_text(
                re.compile("死神|Reaper Event Monitor|揮刀|虛擬薄膜鍵盤"), use_inner_text=True)

        expect(page.locator("#simulation")).not_to_have_attribute("open", "")
        expect(panel.locator("#presentation-controls button")).to_have_count(3)
        for label in ("初始化情境", "沿用目前狀態", "下一個情境", "重設模擬場景"):
            expect(page.get_by_role("button", name=label, exact=True)).to_have_count(0)
        fresh = operator.request.get(BASE + "/api/state/dashboard").json()
        legacy = operator.request.post(BASE + "/api/demo/controller", data={
            "key": "1", "action": "press", "source": "pc", "client": "1" * 32,
            "scene": fresh["scene"], "instance": fresh["instance"],
        })
        assert legacy.ok
        page.wait_for_function("window.dashboardState?.controller?.visible === true")
        assert_hidden(page)
        choose(1, "Normal Operation")
        assert_hidden(page)
        play.click()
        first_phone = audience.new_page()
        first_phone.goto(BASE + "/patient")
        first_phone.get_by_label("症狀描述").fill("測試自動聚焦")
        first_phone.get_by_label("候診位置").select_option("A")
        first_phone.get_by_role("button", name="確認掛號").click()
        expect(first_phone.locator(".case-id")).to_have_text(re.compile(r"P\d+"))
        expect(page.locator('#case-search [name="person"]')).to_have_value(first_phone.locator(".case-id").text_content())
        first_phone.close()
        choose(3, "Bounded Aging")
        expect(page.locator("#clinic-queue")).to_have_class(re.compile(r"\bscenario-highlight\b"))
        expect(panel.locator("#presentation-result")).to_contain_text("Priority 5")
        before = operator.request.get(BASE + "/api/state/dashboard").json()
        replay.click()
        page.wait_for_function("""async before => {
            const state = await (await fetch('/api/state/dashboard')).json();
            return state.instance !== before;
        }""", arg=before["instance"])
        expect(panel.locator("#presentation-status")).to_contain_text("Ready")
        replayed = operator.request.get(BASE + "/api/state/dashboard").json()
        assert replayed["simulation"]["clock_ms"] == before["simulation"]["clock_ms"]
        assert replayed["simulation"]["spawned"] == before["simulation"]["spawned"]
        choose(5, "Ambulance Arrival")
        advanced = page.locator("#simulation > summary")
        advanced.click()
        page.locator('[name="aging_interval"]').fill("18")
        page.get_by_role("button", name="套用 Aging 間隔").click()
        expect(page.locator("#aging-summary")).to_contain_text("18 個模擬秒")
        advanced.click()
        play.click()
        expect(panel.locator("#presentation-status")).to_contain_text("Running")
        expect(play).to_have_text("暫停")
        page.keyboard.press("Numpad1")
        assert_hidden(page)
        page.keyboard.press("KeyB")
        expect(page.locator("#events")).to_contain_text("救護車抵達")
        expect(page.locator("#ambulance-bay")).to_have_class(re.compile(r"\bscenario-highlight\b"))
        expect(page.locator('[data-patient][data-stage="triage"]').first).to_be_visible()
        state = operator.request.get(BASE + "/api/state/dashboard").json()
        amb = next(p for p in state["patients"] if p["ambulance"])
        expect(page.locator(f'[data-patient="{amb["code"]}"]')).to_have_attribute("data-pose", "lying")
        assert amb["location"] == "AMB" and not amb["ambulance_triaged"]
        assert "reaper_monitor" not in state

        choose(6, "Resource Contention")
        emergency = page.locator("#emergency-tasks")
        expect(emergency.get_by_role("heading", level=3)).to_contain_text("Emergency Tasks")
        expect(page.locator("#nursing-load")).to_have_text(re.compile(r"護理師忙碌 [1-9]／9"))
        expect(emergency.locator("[data-emergency-patient]")).to_have_count(3)
        state = operator.request.get(BASE + "/api/state/dashboard").json()
        waiting = next(p for p in state["patients"] if p["status"] == "wait_er")
        card = emergency.locator(f'[data-emergency-patient="{waiting["id"]}"]')
        expect(card).to_contain_text("急救床已滿")
        expect(card).to_contain_text(waiting["trolley"])
        card.locator(":scope > h4").get_by_role("button", name=waiting["code"], exact=True).click()
        expect(page.locator('#case-search [name="person"]')).to_have_value(waiting["code"])

        choose(7, "Observation & Deterioration")
        ward = page.locator("#observation-beds [data-observation-bed]")
        expect(ward).to_have_count(4)
        expect(watcher.locator("#observation-beds [data-observation-bed]")).to_have_count(4)
        expect(ward.first).to_contain_text("N09")
        expect(ward.last).to_contain_text(re.compile(r"下次 \d\d:\d\d"))
        expect(page.locator("#routine-tasks")).to_contain_text("巡房")
        play.click()
        panel.get_by_role("button", name="觸發留觀異常").click()
        expect(ward.last).to_contain_text("已通知主責醫師")
        expect(emergency).to_contain_text("緊急評估")

        choose(9, "Hardware Interaction")
        assert any("手機測試病例" in message for message in confirmations)
        assert_hidden(page)
        assert_hidden(watcher)
        play.click()
        expect(panel.locator("#presentation-status")).to_contain_text("Running")
        page.keyboard.press("Numpad1")
        monitor = page.locator("#reaper-monitor")
        reaper = page.locator(".grim-reaper")
        expect(reaper).to_be_visible()
        expect(monitor).to_contain_text("死神已召喚")
        expect(watcher.locator("#reaper-monitor")).to_be_visible()
        page.keyboard.press("Numpad7")
        expect(reaper).to_have_attribute("data-mode", "patrol")
        page.keyboard.press("ArrowRight")
        expect(reaper).to_have_attribute("data-mode", "manual")
        page.keyboard.press("Numpad5")
        expect(reaper).to_have_attribute("data-mode", "tracking")
        page.wait_for_function("""() => {
            const actor = document.querySelector('[data-patient].reaper-target[data-stage="consulting"]');
            const reaper = document.querySelector(".grim-reaper");
            return actor && reaper && Math.hypot((parseFloat(reaper.style.left) - parseFloat(actor.style.left)) * 1.6,
                                                 parseFloat(reaper.style.top) - parseFloat(actor.style.top)) < 9.5;
        }""", timeout=36000)
        page.keyboard.press("KeyA")
        expect(monitor).to_contain_text(re.compile(r"命中 S\d+｜緊急評估任務 #\d+"))
        snapshot = operator.request.get(BASE + "/api/state/dashboard").json()
        hit = next(event for event in snapshot["reaper_monitor"]["events"] if event["kind"] == "hit")
        assert any(t["id"] == hit["task_id"] and t["patient_id"] == hit["patient_id"] and t["source"] == "reaper"
                   for t in snapshot["tasks"])
        play.click()
        expect(panel.locator("#presentation-status")).to_contain_text("Paused")
        expect(play).to_have_text("繼續")
        page.keyboard.press("Numpad9")
        expect(reaper).to_have_count(0)
        expect(monitor).to_contain_text("死神已隱藏")
        page.reload()
        expect(monitor).to_contain_text("緊急評估任務")
        page.evaluate("window.dashboardSocket.close()")
        expect(page.locator("#transport")).to_have_text("WebSocket 重連中")
        expect(page.locator("#transport")).to_have_text("WebSocket 已連線")
        expect(monitor).to_contain_text("緊急評估任務")

        panel.get_by_text("開放手機掛號", exact=True).click()
        qr = page.get_by_alt_text("開啟病患掛號的 QR Code")
        expect(qr).to_be_visible()
        page.wait_for_function("document.querySelector('#presentation-registration img').naturalWidth > 0")
        link = page.locator("#presentation-patient-url")
        expect(link).to_have_attribute("href", BASE + "/patient")
        phones = [context.new_page() for context in (audience, browser.new_context(is_mobile=True))]
        for patient in phones:
            patient.goto(link.get_attribute("href"))
            patient.get_by_label("症狀描述").fill("觀眾手機掛號")
            patient.get_by_label("候診位置").select_option("A")
        for patient in phones:
            patient.get_by_role("button", name="確認掛號").click()
        codes = []
        for patient in phones:
            case = patient.locator(".case-id")
            expect(case).to_have_text(re.compile(r"P\d+"))
            codes.append(case.text_content())
            patient.get_by_role("button", name="緊急求助").click()
        assert len(set(codes)) == 2
        for code in codes:
            expect(page.locator("#emergency-reports")).to_contain_text(code)
        reset.click()
        expect(panel.locator("#presentation-status")).to_have_text("選擇展示情境")
        expect(watcher.locator("#presentation-status")).to_have_text("選擇展示情境")
        for patient in phones:
            expect(patient.get_by_role("button", name="確認掛號")).to_be_visible()
        assert_hidden(page)
        assert_hidden(watcher)
        assert not errors, errors
        print("Chromium: scenario hints, ambulance, keyboard, monitor, reconnect, QR & independent phones PASS")


if __name__ == "__main__":
    main()
