"""Exercise the full P07 transfer and concurrent trolley movement in Chromium."""

import os
from math import isclose

from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, demo_control, staff_page, wait_for_task
from browser_simulation import WALKING, coordinates, register


def button(page, name):
    return page.get_by_role("button", name=name, exact=True)


def trolley_demo(browser, dashboard, nurse, doctor):
    demo_control(nurse, "載入 P07 推床展示")
    patient = register(browser)
    expect(patient.locator(".case-id")).to_have_text("P07")
    nurse.locator("#role").select_option("N01")
    nurse.get_by_text("P07｜候診區 A").click()
    button(nurse, "開始檢傷").click()
    expect(patient.get_by_text("檢傷中", exact=True)).to_be_visible(timeout=9000)
    nurse.get_by_label("看診後可能需要留觀床").check()
    button(nurse, "完成檢傷").click()
    expect(dashboard.locator('[data-patient="P07"]')).not_to_contain_text("需床")
    button(doctor, "開始看診").click()
    doctor.get_by_label("看診後安排").select_option("bed")
    button(doctor, "完成看診").click()

    bed = dashboard.locator('[data-bed="B01"]')
    cart = dashboard.locator('[data-trolley="T01"]')
    actor = dashboard.locator('[data-nurse="N03"]')
    expect(bed).to_have_attribute("data-status", "reserved")
    expect(patient.get_by_text("床位已預留", exact=True)).to_be_visible()
    expect(patient.locator(".case-details").first).to_contain_text("診療室 2")
    expect(patient.locator(".case-details").first).to_contain_text("B01")
    expect(dashboard.locator('[data-location="R2"]')).to_contain_text("P07")
    nurse.locator("#role").select_option("N03")
    parked = coordinates(cart)
    button(nurse, "接單並前往").click()
    expect(actor).to_have_attribute("data-stage", "fetch_cart")
    expect(actor).to_have_class(WALKING)
    assert coordinates(cart) == parked
    expect(cart).to_have_attribute("data-stage", "to_patient", timeout=8000)
    assert not cart.evaluate("cart => cart.classList.contains('loaded')")
    expect(patient.get_by_text("護理師前往中", exact=True)).to_be_visible()
    expect(cart).to_have_attribute("data-stage", "awaiting_pickup", timeout=8000)
    expect(dashboard.locator('[data-location="R2"]')).to_contain_text("P07")

    button(nurse, "已接到病患").click()
    expect(cart).to_have_attribute("data-stage", "to_bed")
    expect(patient.get_by_text("移動中", exact=True)).to_be_visible()
    expect(dashboard.locator('[data-location="R2"]')).not_to_contain_text("P07")
    start = coordinates(cart)
    dashboard.reload(wait_until="domcontentloaded")
    expect(cart).to_have_attribute("data-stage", "to_bed")
    assert coordinates(cart) != start
    expect(cart).to_contain_text("P07")
    expect(dashboard.locator('[data-patient="P07"]')).to_be_hidden()
    dashboard.wait_for_function("""() => {
        const cart = document.querySelector("[data-trolley=T01]");
        const x = parseFloat(cart.style.left), y = parseFloat(cart.style.top);
        return x > 51 && x < 65 && Math.abs(y - 49) < .1;
    }""", timeout=7500)
    assert cart.get_attribute("data-direction") == "east"

    # Put another tab in front while the cart finishes its path.
    other = dashboard.context.new_page()
    other.goto(BASE + "/patient")
    other.bring_to_front()
    other.wait_for_timeout(6500)
    dashboard.bring_to_front()
    expect(cart).to_have_attribute("data-stage", "awaiting_delivery")
    bedside = coordinates(cart)
    assert isclose(bedside[0], 58, abs_tol=.1) and isclose(bedside[1], 68, abs_tol=.1)
    expect(bed).to_have_attribute("data-status", "reserved")
    expect(patient.get_by_text("移動中", exact=True)).to_be_visible()
    dashboard.reload()
    expect(cart).to_have_attribute("data-stage", "awaiting_delivery")
    assert coordinates(cart) == bedside
    dashboard.evaluate("window.dashboardSocket.close()")
    expect(dashboard.locator("#transport")).to_have_text("WebSocket 重連中")
    expect(dashboard.locator("#transport")).to_have_text("WebSocket 已連線")
    expect(cart).to_have_attribute("data-stage", "awaiting_delivery")
    assert coordinates(cart) == bedside
    if os.getenv("ER_TRANSPORT_SCREENSHOT"):
        dashboard.screenshot(path=os.environ["ER_TRANSPORT_SCREENSHOT"], full_page=True)
    button(nurse, "確認送達").click()
    expect(bed).to_have_attribute("data-status", "occupied")
    expect(patient.get_by_text("已入住", exact=True)).to_be_visible()
    expect(cart).to_have_attribute("data-stage", "returning")
    expect(dashboard.locator('[data-patient="P07"]')).to_be_visible()
    expect(cart).to_have_attribute("data-stage", "available", timeout=8500)
    assert coordinates(cart) == parked
    other.close()


def concurrent_demo(browser, dashboard, nurse):
    demo_control(nurse, "載入 P07 推床展示")
    staff = nurse.context.request

    def post(path, **data):
        response = staff.post(BASE + path, data=data)
        assert response.ok, response.text()
        return response.json()

    def state():
        return staff.get(BASE + "/api/state/dashboard").json()

    def advance(task, action, **data):
        if action in {"pickup", "deliver"}:
            wait_for_task(staff, task, "pickup_ready" if action == "pickup" else "delivery_ready")
        return post(f"/api/staff/task/{task['id']}", role=task["nurse"], lease=task["lease"],
                    instance=state()["instance"], action=action, **data)

    work = []
    for doctor in ("D02", "D01"):
        phone = register(browser)
        expect(phone.locator(".case-id")).to_be_visible()
        case = state()["patients"][-1]
        triage = post(f"/api/staff/triage/{case['id']}/start", role="N01", instance=state()["instance"])
        expect(dashboard.locator(f'[data-task="{triage["id"]}"]')).to_contain_text("檢傷中", timeout=9000)
        advance(triage, "complete", level=3, needs_bed=True)
        path = f"/api/staff/visit/{case['id']}"
        post(path, role=doctor, action="start")
        post(path, role=doctor, action="finish", outcome="bed")
        work.append(next(t for t in state()["tasks"] if t["kind"] == "transport" and t["patient_id"] == case["id"]))
    for task in work:
        advance(task, "accept")
    for task in work:
        advance(task, "pickup")
    expect(dashboard.locator(".trolley.loaded")).to_have_count(2)
    assert work[0]["trolley"] != work[1]["trolley"]
    first, second = [dashboard.locator(f'[data-trolley="{task["trolley"]}"]') for task in work]
    assert coordinates(first) != coordinates(second)
    assert first.get_attribute("data-stage") == second.get_attribute("data-stage") == "to_bed"
    for task in work:
        advance(task, "deliver")
    expect(dashboard.locator('.trolley[data-stage="returning"]')).to_have_count(2)
    expect(dashboard.locator('.trolley[data-stage="available"]')).to_have_count(10, timeout=8500)


def main():
    with sync_playwright() as playwright:
        options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
        with playwright.chromium.launch(**options) as browser:
            surface = browser.new_context(viewport={"width": 1440, "height": 1024})
            dashboard = surface.new_page()
            dashboard.add_init_script("""window.WebSocket = class extends window.WebSocket {
                constructor(...options) {
                    super(...options);
                    window.dashboardSocket = this;
                }
            }""")
            errors = []
            dashboard.on("pageerror", lambda error: errors.append(str(error)))
            dashboard.goto(BASE + "/dashboard")
            nurse = staff_page(browser.new_context(viewport={"width": 390, "height": 844}))
            doctor = staff_page(browser.new_context(viewport={"width": 390, "height": 844}))
            doctor.locator("#role").select_option("D02")
            trolley_demo(browser, dashboard, nurse, doctor)
            concurrent_demo(browser, dashboard, nurse)
            assert not errors, errors
    print("Chromium: P07 檢傷、取空床、走廊推床、重整、重連及切換分頁、床旁等待、歸還與兩床並行通過")


if __name__ == "__main__":
    main()
