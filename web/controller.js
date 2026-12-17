import { $, request } from "./shared.js";

const definitions = [
  ["1", "召喚死神"], ["2", "向上移動"], ["3", "切換目標"], ["A", "揮刀攻擊"],
  ["4", "向左移動"], ["5", "鎖定追蹤"], ["6", "向右移動"], ["B", "救護車抵達"],
  ["7", "切換巡遊"], ["8", "向下移動"], ["9", "隱藏死神"], ["C", "多人求助"],
  ["*", "降低倍速"], ["0", "暫停／繼續"], ["#", "提高倍速"], ["D", "留觀惡化"],
];
const directions = new Set(["2", "4", "6", "8"]);
const codes = {
  ArrowUp: "2", ArrowLeft: "4", ArrowRight: "6", ArrowDown: "8",
  NumpadAdd: "#", NumpadSubtract: "*", NumpadMultiply: "*", Space: "0",
};
const results = {
  ready: "待操作", hidden: "死神未召喚", summoned: "已召喚死神", manual: "切換手動控制",
  selected: "已選擇目標", tracking: "正在追蹤病患", patrol: "已開啟巡遊",
  swinging: "揮刀中", cancelled: "已取消揮刀", hit: "命中，已請護理師緊急評估", miss: "落空，目標已移動或失去資格",
  no_target: "沒有有效目標", out_of_range: "目標超出攻擊範圍", cooldown: "攻擊冷卻中",
  paused_or_hidden: "請先召喚死神並開始模擬", event_cooldown: "展示事件冷卻中",
  start_required: "請先開始模擬", ambulance: "救護車抵達，等待推床接駁",
  surge: "已觸發同時緊急求助", observation: "已通知主責醫師與護理師",
  no_observation: "沒有符合條件的留觀病患", active_aid: "留觀病患已有緊急評估任務", capacity: "展示容量不足",
};

export function createController(devMode) {
  const panel = $("#demo-controller");
  const keypad = $("#virtual-keypad");
  const pc = $("#pc-keypad");
  const client = Array.from(crypto.getRandomValues(new Uint8Array(16)), value => value.toString(16).padStart(2, "0")).join("");
  const buttons = new Map();
  let state;
  let held;
  let delay, repeat, light;
  let sent = Promise.resolve();
  let repeating = false;
  let lastEvent;
  let connected = true;
  let activeButton;

  for (const [key, name] of definitions) {
    const button = document.createElement("button");
    button.type = "button";
    button.dataset.key = key;
    button.innerHTML = `<b>${key}</b><small>${name}</small>`;
    button.setAttribute("aria-label", `${key} ${name}`);
    keypad.append(button);
    buttons.set(key, button);
    if (directions.has(key)) {
      button.addEventListener("pointerdown", event => {
        if (event.button !== 0 || button.disabled) return;
        event.preventDefault();
        button.setPointerCapture(event.pointerId);
        hold(key, "virtual", event.pointerId);
      });
      for (const event of ["pointerup", "pointercancel", "lostpointercapture"]) {
        button.addEventListener(event, e => {
          if (held?.source === "virtual" && held.identity === e.pointerId) release();
        });
      }
      button.addEventListener("click", event => {
        if (event.detail === 0) send(key, "press", "virtual");
      });
    } else {
      button.addEventListener("click", () => send(key, "press", "virtual"));
    }
  }

  function allowed() {
    return connected && state?.demo && state.authenticated && state.online && state.controller?.enabled;
  }

  function send(key, action, source) {
    if (!allowed() || (action === "repeat" && repeating)) return;
    const { scene, instance } = state;
    if (action === "repeat") repeating = true;
    sent = sent.then(async () => {
      if (!allowed() || scene !== state.scene || instance !== state.instance ||
          (action === "repeat" && (held?.key !== key || held.source !== source))) return;
      await request("/api/demo/controller", { key, action, source, scene, instance, client });
    }).catch(error => {
      $("#controller-result").textContent = error.message;
    }).finally(() => {
      if (action === "repeat") repeating = false;
    });
  }

  function release() {
    clearTimeout(delay);
    clearInterval(repeat);
    if (held) send(held.key, "release", held.source);
    held = null;
  }

  function hold(key, source, identity) {
    release();
    if (!allowed()) return;
    held = { key, source, identity };
    send(key, "press", source);
    delay = setTimeout(() => {
      send(key, "repeat", source);
      repeat = setInterval(() => send(key, "repeat", source), 100);
    }, 300);
  }

  function keyFor(event) {
    if (event.code in codes) return codes[event.code];
    if (/^Numpad[0-9]$/.test(event.code)) return event.code.at(-1);
    if (event.key === "-") return "*";
    if (event.key === "+") return "#";
    return event.key.toUpperCase();
  }

  pc.addEventListener("change", () => {
    if (!pc.checked) release();
    pc.blur();
  });
  window.addEventListener("keydown", event => {
    if (!allowed() || !(state.presentation?.stage || pc.checked) || event.defaultPrevented || event.ctrlKey || event.metaKey || event.altKey ||
        event.isComposing || event.target.closest("input, textarea, select, button, form, [contenteditable], [role=textbox]")) return;
    const key = keyFor(event);
    if (!buttons.has(key)) return;
    if (state.presentation?.stage && /[1-9A]/.test(key) && state.presentation.stage !== 9) return;
    event.preventDefault();
    if (event.repeat) return;
    if (directions.has(key)) hold(key, "pc", event.code);
    else send(key, "press", "pc");
  });
  window.addEventListener("keyup", event => {
    if (held?.source === "pc" && held.identity === event.code) release();
  });
  window.addEventListener("blur", release);
  document.addEventListener("visibilitychange", () => { if (document.hidden) release(); });
  document.addEventListener("focusin", event => {
    if (held?.source === "pc" && event.target.closest("input, textarea, select, button, form, [contenteditable]")) release();
  });

  function update(snapshot) {
    if (!snapshot.online || state?.instance !== snapshot.instance || state?.scene !== snapshot.scene ||
        state?.presentation?.stage !== snapshot.presentation?.stage ||
        (state?.simulation?.running && !snapshot.simulation?.running)) release();
    state = snapshot;
    panel.hidden = !devMode || !state.online || !state.demo || !state.authenticated || Boolean(state.presentation?.stage);
    if (panel.hidden) panel.open = false;
    const c = state.controller;
    for (const button of buttons.values()) button.disabled = !allowed();
    pc.disabled = !allowed();
    if (!c || panel.hidden) return;
    const key = c.last_key;
    if (key && lastEvent !== `${state.instance}:${key.event_id}`) {
      lastEvent = `${state.instance}:${key.event_id}`;
      clearTimeout(light);
      activeButton?.classList.remove("pressed");
      activeButton = buttons.get(key.key);
      if (state.clock_ms - key.timestamp < 700) {
        activeButton?.classList.add("pressed");
        light = setTimeout(() => activeButton?.classList.remove("pressed"), 360);
      }
    }
    const gpio = { disabled: "未啟用", error: "初始化或讀取失敗，PC 與虛擬鍵盤仍可用",
      edge: "GPIO 邊緣事件", polling: "GPIO 輪詢" };
    const source = { pc: "PC Keyboard", virtual: "Virtual Keypad", gpio: "RPi GPIO" };
    $("#controller-connection").textContent = `GPIO 鍵盤 ${gpio[c.gpio]}｜最近按鍵 ${key ? `${key.key}・${source[key.source]}` : "—"}`;
    const mode = { manual: "手動", patrol: "自動巡遊", tracking: "目標追蹤" };
    const target = state.patients.find(p => p.id === c.target)?.code;
    const cooldown = Math.max(0, (c.cooldown_until - state.simulation.clock_ms) / 1000);
    $("#controller-state").textContent = `${c.visible ? mode[c.mode] : "未召喚"}｜目標 ${target || "—"}｜冷卻 ${cooldown.toFixed(1)} 秒｜${state.simulation.speed}× ${state.simulation.running ? "執行中" : "暫停"}`;
    $("#controller-result").textContent = c.enabled
      ? `${results[c.result]}｜最近攻擊 ${results[c.attack_result]}`
      : "請使用 ER_DEMO=1 啟動 C Core。";
    const response = c.responded ? `${(c.response_ms / c.responded / 1000).toFixed(1)} 秒` : "—";
    $("#controller-stats").textContent = `揮刀 ${c.attacks} 次｜命中 ${c.hits} 次｜惡化 ${c.deteriorations} 人｜平均護理反應 ${response}｜待完成 ${c.waiting} 人｜已處置 ${c.completed} 人`;
  }

  return { update, setConnected(value) {
    if (!value) release();
    connected = value;
    if (state) update(state);
  } };
}
