"""Validate the live Demo controller and time-based sprites in Chromium."""
import os

import re
from playwright.sync_api import expect, sync_playwright

from browser_demo import BASE, staff_page
from browser_schedule import post
from browser_simulation import coordinates


def main():
    options = {"executable_path": os.environ["ER_CHROMIUM"]} if os.getenv("ER_CHROMIUM") else {}
    with sync_playwright() as playwright, playwright.chromium.launch(**options) as browser:
        context = browser.new_context(reduced_motion="reduce", viewport={"width": 1440, "height": 1000})
        staff_page(context)
        post(context.request, "/api/demo/load", scenario="consult")
        post(context.request, "/api/demo/simulation", action="reset", seed=43, initial=5, interval=30, speed=1)
        screen = context.new_page()
        errors = []
        screen.on("pageerror", lambda error: errors.append(str(error)))
        screen.goto(BASE + "/dashboard?developer=1")
        expect(screen.locator("#transport")).to_have_text("WebSocket 已連線")
        expect(screen.locator("#floor")).to_have_attribute("data-motion", "full")
        panel = screen.locator("#demo-controller")
        panel.locator("summary").click()
        buttons = panel.locator("[data-key]")
        expect(buttons).to_have_count(16)
        assert buttons.evaluate_all("buttons => buttons.map(button => button.dataset.key).join('')") == "123A456B789C*0#D"
        reaper = screen.locator(".grim-reaper")
        expect(reaper).to_be_hidden()

        screen.locator("#pc-keypad").check()
        screen.keyboard.press("Space")
        expect(screen.locator("#controller-state")).to_contain_text("執行中")
        screen.keyboard.press("Numpad1")
        expect(reaper).to_be_visible()
        assert coordinates(reaper) == [48, 49]
        screen.evaluate("""() => {
            window.reaperSamples = [];
            window.sampleReaper = true;
            function sample() {
                const actor = document.querySelector(".grim-reaper");
                window.reaperSamples.push(parseFloat(actor.style.left));
                if (window.sampleReaper) requestAnimationFrame(sample);
            }
            requestAnimationFrame(sample);
        }""")
        screen.keyboard.down("ArrowRight")
        screen.wait_for_function("window.reaperSamples.some(x => x > 48.05 && x < 51.95)", timeout=3000)
        screen.wait_for_function("window.reaperSamples.some(x => x > 54)", timeout=3600)
        screen.keyboard.up("ArrowRight")
        screen.evaluate("window.sampleReaper = false")
        settled = screen.evaluate("""async () => {
            const deadline = performance.now() + 3500;
            while (performance.now() < deadline) {
                const state = await (await fetch("/api/state/dashboard")).json();
                const motion = state.controller;
                if (state.simulation.clock_ms >= motion.move_at + motion.move_ms) return motion;
                await new Promise(resolve => setTimeout(resolve, 100));
            }
            throw new Error("Controller movement did not settle");
        }""")
        screen.wait_for_function("""([x, y]) => {
            const actor = document.querySelector(".grim-reaper");
            return Math.abs(parseFloat(actor.style.left) - x) < .005 &&
                Math.abs(parseFloat(actor.style.top) - y) < .005;
        }""", arg=settled["to"])
        end = coordinates(reaper)
        screen.wait_for_timeout(350)
        assert coordinates(reaper) == end
        assert context.request.get(BASE + "/api/state/dashboard").json()["controller"]["move_at"] == settled["move_at"]

        def press(key, label):
            screen.keyboard.press(key)
            expect(screen.locator("#controller-connection")).to_contain_text(f"最近按鍵 {label}・PC Keyboard")

        press("4", "4")
        press("ArrowUp", "2")
        press("Numpad8", "8")
        press("7", "7")
        expect(reaper).to_have_attribute("data-mode", "patrol")
        press("3", "3")
        screen.wait_for_timeout(150)
        screen.keyboard.press("3")
        expect(screen.locator("#controller-state")).to_contain_text("P08")
        press("Numpad5", "5")
        expect(reaper).to_have_attribute("data-mode", "tracking")
        screen.wait_for_function("""() => {
            const actor = document.querySelector(".grim-reaper");
            return Math.hypot((parseFloat(actor.style.left) - 51.4) * 1.6,
                parseFloat(actor.style.top) - 34) < 11;
        }""", timeout=8500)

        watcher = browser.new_page()
        watcher.goto(BASE + "/dashboard")
        expect(watcher.locator(".grim-reaper")).to_have_attribute("data-mode", "tracking")
        # An authenticated staff view controls the same server-side character seen by spectators.
        assert abs(coordinates(watcher.locator(".grim-reaper"))[1] - coordinates(reaper)[1]) < 6
        press("a", "A")
        expect(screen.locator("#controller-result")).to_contain_text("命中")
        expect(watcher.locator('[data-patient="P08"]')).to_have_class(re.compile(r"\breaper-hit\b"))
        assert any(task["source"] == "reaper" for task in context.request.get(
            BASE + "/api/state/dashboard").json()["tasks"])

        press("NumpadAdd", "#")
        expect(screen.locator("#controller-state")).to_contain_text("2×")
        press("-", "*")
        expect(screen.locator("#controller-state")).to_contain_text("1×")
        press("b", "B")
        expect(screen.locator("#controller-result")).to_contain_text("救護車")
        expect(screen.locator("#ambulance-bay")).to_have_attribute("data-arriving", "true")
        press("c", "C")
        expect(screen.locator("#controller-result")).to_contain_text("同時緊急求助")
        press("d", "D")
        expect(screen.locator("#controller-result")).to_contain_text("留觀病患")
        press("0", "0")
        expect(screen.locator("#controller-state")).to_contain_text("暫停")
        frozen = coordinates(reaper)
        screen.wait_for_timeout(450)
        assert coordinates(reaper) == frozen

        screen.locator('#simulation-controls [name="seed"]').fill("9")
        expect(reaper).to_be_visible()
        screen.locator('#simulation-controls [name="seed"]').press("a")
        expect(screen.locator("#controller-connection")).to_contain_text("最近按鍵 0・PC Keyboard")
        screen.locator('#simulation-controls [name="seed"]').evaluate("input => input.blur()")
        press("9", "9")
        expect(reaper).to_be_hidden()
        expect(watcher.locator(".grim-reaper")).to_be_hidden()

        panel.locator('[data-key="1"]').click()
        expect(reaper).to_be_visible()
        expect(screen.locator("#controller-connection")).to_contain_text("1・Virtual Keypad")
        screen.locator("#motion-mode").select_option("system")
        expect(screen.locator("#floor")).to_have_attribute("data-motion", "reduced")
        screen.reload()
        expect(screen.locator("#motion-mode")).to_have_value("system")
        expect(reaper).to_be_visible()
        screen.locator("#motion-mode").select_option("reduced")
        expect(screen.locator("#floor")).to_have_attribute("data-motion", "reduced")
        screen.locator("#motion-mode").select_option("full")
        expect(screen.locator("#floor")).to_have_attribute("data-motion", "full")
        assert not errors, errors
    print("Chromium：16 鍵、虛擬鍵盤、移動中間座標、長按放開、命中同步、暫停及動畫偏好通過")


if __name__ == "__main__":
    main()
