"""Run the live floor and simulation acceptance checks against an isolated Demo server."""

import os
import re
from math import isclose
from time import monotonic

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, claim, demo_control, staff_page

WALKING = re.compile(r"\bwalking\b")


def coordinates(actor):
    return actor.evaluate("actor => [parseFloat(actor.style.left), parseFloat(actor.style.top)]")


def follow(page, selector):
    page.evaluate("""selector => {
        window.routeSamples = [];
        const actor = document.querySelector(selector);
        let seenWalking = false;
        function sample() {
            const walking = actor.classList.contains("walking");
            seenWalking ||= walking;
            if (seenWalking) window.routeSamples.push([parseFloat(actor.style.left), parseFloat(actor.style.top)]);
            if (walking || !seenWalking) requestAnimationFrame(sample);
        }
        sample();
    }""", selector)


def verify_corridor(path, left, right, start_y):
    assert len(path) >= 4, path
    assert any(isclose(y, 49, abs_tol=.05) and left < x < right for x, y in path), path[::10]
    assert any(x < 23 and y < 41 for x, y in path), path[::10]
    assert all(y <= start_y + .1 and (y >= 41.9 or x < 23) for x, y in path), path[::10]


def register(browser):
    patient = browser.new_page(viewport={"width": 390, "height": 844})
    patient.goto(BASE + "/patient")
    patient.get_by_label("症狀描述").fill("人物移動展示")
    patient.get_by_label("候診位置").select_option("A")
    patient.get_by_role("button", name="確認掛號").click()
    return patient


def check_manual_routes(browser, page, nurse):
    demo_control(nurse, "載入 P08 看診與求助")
    patient = claim_patient(browser, "P08")
    patient.get_by_role("button", name="緊急求助").click()
    response = nurse.context.request.get(BASE + "/api/state/dashboard").json()
    responder = next(t["nurse"] for t in response["tasks"] if t["kind"] == "aid" and t["patient"] == "P08")
    nurse.locator("#role").select_option(responder)
    selector = f'[data-nurse="{responder}"]'
    actor = page.locator(selector)
    expect(actor).to_have_attribute("data-stage", "assigned")
    reduced = browser.new_page(reduced_motion="reduce")
    reduced.goto(BASE + "/dashboard")
    reduced.locator("#motion-mode").select_option("system")
    reduced_nurse = reduced.locator(selector)
    expect(reduced_nurse).to_have_attribute("data-stage", "assigned")
    nurse.get_by_role("button", name="接單並出發").click()
    expect(actor).to_have_class(WALKING)
    assert actor.evaluate("""actor =>
        actor.getAnimations({subtree: true}).some(animation => animation.playState === "running")""")
    started = monotonic()
    before = coordinates(actor)

    page.reload(wait_until="domcontentloaded")
    expect(actor).to_have_class(WALKING)
    reloaded = coordinates(actor)
    assert reloaded != before, (before, reloaded)

    follow(page, selector)
    page.evaluate("window.dashboardSocket.close()")
    expect(page.locator("#transport")).to_have_text("WebSocket 重連中")
    expect(page.locator("#transport")).to_have_text("WebSocket 已連線", timeout=4000)
    expect(actor).to_have_attribute("data-stage", "at_door", timeout=7500)
    assert monotonic() - started < 7.4
    path = page.evaluate("window.routeSamples")
    assert all(y >= 41.9 for _, y in path), path[::10]
    assert coordinates(actor) == [50, 42]
    expect(page.locator("#tasks")).to_contain_text("等待醫護確認抵達")
    expect(reduced_nurse).to_have_attribute("data-stage", "at_door")
    assert not reduced_nurse.evaluate("actor => actor.classList.contains('walking')")
    expect(reduced.locator("#tasks")).to_contain_text("等待醫護確認抵達")
    expect(patient.get_by_text("護理師已接單，正在前往")).to_be_visible()
    reduced.close()
    nurse.get_by_role("button", name="已抵達").click()
    expect(actor).to_have_attribute("data-stage", "arrived")
    expect(patient.get_by_text("醫護已抵達，正在評估")).to_be_visible()
    page.wait_for_function("selector => parseFloat(document.querySelector(selector).style.top) < 42", arg=selector)
    nurse.get_by_role("button", name="完成評估").click()

    demo_control(nurse, "載入 P07 一般看診")
    registered = register(browser)
    expect(registered.locator(".case-id")).to_have_text("P07")
    visitor = page.locator('[data-patient="P07"]')
    expect(visitor).to_have_class(WALKING)
    origin = coordinates(visitor)
    page.wait_for_function("""origin => {
        const actor = document.querySelector("[data-patient=P07]");
        return Math.abs(parseFloat(actor.style.top) - origin[1]) > 3;
    }""", arg=origin)
    nurse.locator("#role").select_option("N01")
    nurse.get_by_text("P07｜候診區 A").click()
    nurse.get_by_role("button", name="開始檢傷").click()
    nurse.get_by_role("button", name="完成檢傷").click()
    expect(registered.get_by_text("請至診療室 2", exact=False)).to_be_visible()
    expect(visitor).to_have_attribute("data-stage", "called")
    follow(page, '[data-patient="P07"]')
    expect(visitor).not_to_have_class(WALKING, timeout=7500)
    verify_corridor(page.evaluate("window.routeSamples"), 30, 50, 94)
    assert coordinates(visitor) == [50, 42]


def claim_patient(browser, code):
    phone = browser.new_page(viewport={"width": 390, "height": 844})
    claim(phone, code)
    return phone


def check_simulation(browser, page, nurse):
    expect(page.locator("#simulation-login")).to_be_visible()
    page.locator("#simulation-login").get_by_label("院內帳號").fill("er")
    page.locator("#simulation-login").get_by_label("密碼").fill("er-demo")
    page.get_by_role("button", name="登入啟用控制").click()
    form = page.locator("#simulation-controls")
    expect(form).to_be_visible()
    form.get_by_label("初始病患").fill("10")
    form.get_by_label("模擬速度").select_option("2")
    form.get_by_role("button", name="重設模擬場景").click()
    expect(page.locator("#simulation-status")).to_contain_text("已暫停 · 10 位到院")
    expect(page.locator(".actor.simulated")).to_have_count(10)
    form.get_by_role("button", name="同時求助與搶占").click()
    expect(page.locator("#emergency-tasks")).to_contain_text("等待護理人力")
    expect(page.locator("#events")).to_contain_text("暫停")
    expect(page.locator("#statistics")).to_contain_text("搶占次數")
    expect(page.locator("#timeline [data-timeline-task]").first).to_be_visible()

    before = page.request.get(BASE + "/api/state/dashboard").json()
    simulated = {t["id"] for t in before["tasks"] if t["source"] == "simulation"}
    form.get_by_role("button", name="重設模擬場景").click()
    page.wait_for_function("""async scene => {
        const response = await fetch('/api/state/dashboard');
        return (await response.json()).scene > scene;
    }""", arg=before["scene"])
    after = page.request.get(BASE + "/api/state/dashboard").json()
    assert simulated.isdisjoint(t["id"] for t in after["tasks"])
    assert any(t.get("reception") for t in after["tasks"])
    form.get_by_role("button", name="救護車抵達").click()
    expect(page.locator("#events")).to_contain_text("救護車抵達")
    form.get_by_role("button", name="B・自行到院危急").click()
    support = page.locator('[data-doctor="D04"]')
    follow(page, '[data-doctor="D04"]')
    form.get_by_role("button", name="開始", exact=True).click()
    expect(page.locator("#simulation-status")).to_contain_text("執行中")
    expect(support).to_have_class(WALKING, timeout=10000)
    expect(support).not_to_have_class(WALKING, timeout=6000)
    assert coordinates(support) == [83.5, 23]
    crossing = [(x, y) for x, y in page.evaluate("window.routeSamples") if 42 < y < 49]
    assert len(crossing) >= 2 and all(isclose(x, 88, abs_tol=.1) for x, _ in crossing), crossing
    expect(page.locator('[data-clinic-room="ER01"]')).to_contain_text("D04")
    expect(page.locator("#resources")).to_contain_text("醫師")
    if os.getenv("ER_SCREENSHOT"):
        form.get_by_role("button", name="同時求助與搶占").click()
        expect(page.locator("#timeline .travel").first).to_be_visible(timeout=5000)
        page.screenshot(path=os.environ["ER_SCREENSHOT"], full_page=True)

    form.get_by_role("button", name="暫停", exact=True).click()
    expect(page.locator("#simulation-status")).to_contain_text("已暫停")
    expect(page.locator(".actor.simulated.walking")).to_have_count(0)
    demo_control(nurse, "載入 P07 一般看診")


def main():
    with sync_playwright() as playwright:
        options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
        with playwright.chromium.launch(**options) as browser:
            page = browser.new_page(viewport={"width": 1440, "height": 1024}, reduced_motion="no-preference")
            page.add_init_script("""window.WebSocket = class extends window.WebSocket {
                constructor(...arguments_) {
                    super(...arguments_);
                    window.dashboardSocket = this;
                }
            }""")
            errors = []
            page.on("pageerror", lambda error: errors.append(str(error)))
            page.goto(BASE + "/dashboard?developer=1")
            nurse = staff_page(browser.new_context(viewport={"width": 390, "height": 844}, is_mobile=True))
            check_manual_routes(browser, page, nurse)
            check_simulation(browser, page, nurse)
            assert not errors, errors
    print("Chromium: 走廊路徑、減少動態效果、重整與 WebSocket 重連、病患叫號、D04 支援與模擬控制通過")


if __name__ == "__main__":
    main()
