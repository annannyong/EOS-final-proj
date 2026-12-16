import { $, $$, request, escapeHtml as esc, kindName, patientStatus, taskStatus } from "./shared.js";

const views = [
  ["系統總覽", "System Overview", "選情境 1，觀察自主分工與背景到院。"],
  ["報到與候診", "Priority Scheduling · Bounded Aging", "情境 2 或 3。檢傷等級不隨 Aging 改變。"],
  ["病床與推床", "Resource Management", "情境 1 或 6。追蹤預留、載人保護、交接及歸還。"],
  ["緊急搶占", "Emergency Preemption · Safe Parking", "情境 4。1× 開始後趁推床歸還時立即按鈴或 SOS。"],
  ["急救與留觀", "Emergency Care · Software Timer", "情境 6 觀察急救、手術，情境 7 觸發留觀異常。"],
  ["負載與燈號", "System Load · Performance", "情境 8。突發到院後關閉自動到院，觀察恢復。"],
  ["實體控制", "Hardware Interaction · Event Queue", "情境 9。用實體鍵盤或 PC 操作。"],
  ["多人互動", "Multiplayer · Centralized Scheduling", "情境 1 或沿用現場狀態。請只用虛構資料。"],
];
const seconds = ms => Math.max(0, Math.ceil(ms / 1000)) + "s";
const player = (id, name) => `<button class="case-link" data-select-case="${id}">${esc(name)} ${id}</button>`;
const taskLabel = t => `#${t.id} P${t.priority} ${t.nurse || "待派"} · ${kindName[t.kind]} ${t.patient || ""} · ${t.status === "suspended" ? "Ⅱ " : ""}${taskStatus[t.status]} ${t.trolley || ""} ${t.park_destination || t.destination || ""}${t.status === "picked_up" ? " 🔒 載人不可搶占" : ""}`;

export function createViews(cases, performanceRows) {
  let view = 1, state, followed, resource, timeline;
  const root = document.body;
  const mode = $("#display-mode");
  $("#view-list").innerHTML = views.map(([label], i) =>
    `<button data-view-id="${i + 1}"><small>0${i + 1}</small> ${label}</button>`).join("");
  function show(enabled) {
    root.classList.toggle("presenting", enabled);
    mode.textContent = enabled ? "開發視角" : "展示視角";
    update(state);
  }
  mode.onclick = () => show(!root.classList.contains("presenting"));
  $("#view-list").onclick = event => {
    const button = event.target.closest("button");
    if (!button) return;
    view = Number(button.dataset.viewId);
    if (view === 8 && state?.demo) {
      $("#lan-link img").src = "/api/demo/patient-qr.svg";
      request("/api/demo/patient-url").then(({url}) => { $("#lan-link").href = url; })
        .catch(() => { $("#lan-link").title = "請確認 LAN 網址"; });
      refreshCodes();
    }
    followed = resource = null;
    cases.clear();
    update(state);
  };
  for (const name of ["eos", "views"]) {
    const toggle = $("#" + name + "-toggle");
    toggle.onclick = () => toggle.setAttribute("aria-expanded", !root.classList.toggle("hide-" + name));
  }
  $("#floor").addEventListener("click", event => {
    const node = event.target.closest("[data-bed],[data-care-slot],[data-trolley],[data-parking-slot],[data-waiting-bay]");
    resource = null;
    if (node) resource = node.dataset.trolley || node.dataset.bed || node.dataset.careSlot || node.dataset.parkingSlot || node.dataset.waitingBay;
    update(state);
  });
  function update(next) {
    if (next?.online && (next.instance !== state?.instance || next.scene !== state?.scene)) {
      followed = resource = timeline = null;
    }
    state = next;
    const enabled = root.classList.contains("presenting");
    for (const node of $$("#floor .tracked, #floor .shield, #floor .urgent-focus, #floor .reservation"))
      node.classList.remove("tracked", "shield", "urgent-focus", "reservation");
    if (!state?.online) {
      $("#live-kpi").textContent = "等待 Core 同步";
      $("#join").hidden = true;
      return;
    }
    const { patients, tasks, simulation: sim, resource_load: load, clinic_schedule: { queues } } = state;
    const resources = [...state.beds, ...state.resources, ...state.waiting_bays, ...state.trolleys];
    const code = id => patients.find(p => p.id === id)?.code || "—";
    const allocation = r => `${r.id || r.location} · ${r.status} · ${code(r.patient_id)} ${r.task_id ? "#" + r.task_id : ""}`;
    const item = resources.find(r => (r.id || r.location) === resource);
    $("#resource-detail").hidden = !item;
    if (item) $("#resource-detail").textContent = allocation(item);
    if (!enabled) return;
    const mark = (id, cls = "tracked") => {
      if (!id) return;
      for (const key of ["case-actor", "rider", "trolley", "corridor-bay", "care-slot", "bed", "location", "waiting-bay"])
        $("#floor [data-" + key + '="' + id + '"]')?.classList.add(cls);
    };
    for (const button of $$("[data-view-id]"))
      button.setAttribute("aria-pressed", Number(button.dataset.viewId) === view);
    const active = patients.filter(p => p.status !== "discharged");
    $("#live-kpi").textContent = `T + ${seconds(sim.clock_ms)}　院內 ${active.length}　候診 ${load.queue}　護理 ${load.resources.nurses.used}/${state.capacity.nurses}　負載 ${load.score.toFixed(1)}%`;
    $("#tech").textContent = views[view - 1][1];
    $("#view-guide").textContent = views[view - 1][2];
    const rows = [];
    const add = (...lines) => rows.push(...lines);
    const highlight = t => {
      [t.nurse, t.patient, t.trolley, t.park_destination, t.destination].forEach(id => mark(id));
      if (t.status === "picked_up" || t.handoff || (t.reception && t.status === "arrived")) [t.nurse, t.trolley].forEach(id => mark(id, "shield"));
      add(taskLabel(t) + (t.handoff ? " · 🔒 等待交接" : t.reception && t.status === "arrived" ? " · 🔒 入口檢傷" : "") + (t.claimed ? " · 自主領單" : " · 中央派工"));
    };
    if (view === 1) {
      add("RPi／C Core → TCP → FastAPI → WebSocket → 各端",
        `自主到院 ${sim.auto_arrivals ? "每 " + sim.interval + " 模擬秒" : "已關閉"} · 診療完成 ${state.performance.visits_done} 人`);
    } else if (view === 2) {
      active.filter(p => ["triage", "triaging", "waiting", "called", "moving_room"].includes(p.status)).forEach(p => mark(p.code));
      for (const q of queues.general) {
        const countdown = sim.aging_interval - q.wait_seconds % sim.aging_interval;
        add(`${q.rank} · ${code(q.patient_id)}　檢傷 ${q.level} → P${q.effective_priority} · 等待 ${q.wait_seconds}s · Aging ×${q.aging_boost} ${q.effective_priority > 3 ? "下次 " + countdown + "s" : "已達上限"}`);
      }
      active.filter(p => p.status === "called" || p.status === "room_reserved").forEach(p => add(`叫號 ${p.code} → ${p.destination}`));
    } else if (view === 3 || view === 4) {
      const all = [...tasks, ...state.history];
      const urgent = all.find(t => t.id === state.presentation?.result?.task_id && t.preempted_task) ||
        all.find(t => t.preempted_task);
      const old = all.find(t => t.id === urgent?.preempted_task);
      if (view === 4 && old) {
        const nurse = "N" + String(old.suspended_nurse).padStart(2, "0");
        mark(urgent.patient, "urgent-focus");
        mark(nurse);
        for (const t of [old, urgent]) highlight(t);
        if (followed !== urgent.id && old.suspended_nurse) {
          cases.follow(nurse);
          followed = urgent.id;
        }
      }
      for (const t of tasks) {
        if (view === 4 && [old, urgent].includes(t)) continue;
        if (t.kind === "transport" || (view === 4 && t.priority <= 1)) highlight(t);
      }
      for (const r of resources.filter(r => r.patient_id || r.task_id)) {
        if (r.status === "reserved") mark(r.id || r.location, "reservation");
        add(allocation(r));
      }
      if (view === 4) add(`逾時改派 ${state.statistics.reassigned} · 恢復 ${state.performance.resumed}`);
    } else if (view === 5) {
      ["ER", "OR", ...state.beds.filter(b => b.patient_id).map(b => b.location)].forEach(id => mark(id));
      for (const k of ["er", "or"]) add(k.toUpperCase() + " 等待 " + (queues[k].map(q => code(q.patient_id)).join("、") || "—"));
      resources.filter(r => /^(ER0|OR0|B)/.test(r.location)).forEach(r => add(allocation(r)));
      for (const p of active.filter(p => p.observation.active || p.needs_er))
        add(`${p.code} · ${patientStatus[p.status]} · 主責 ${p.primary_doctor_id || "—"} ${p.follow_up?.doctor ? "複診 " + p.follow_up.doctor : ""} ${p.observation.active ? "巡房 " + seconds(p.observation.next_round_in_ms) : ""}`);
      tasks.filter(t => t.waiting_support || t.kind === "round").forEach(highlight);
    } else if (view === 6) {
      add($("#resource-load-status").textContent, $("#resource-load-metrics").innerText || [...$$("#resource-load-metrics div")].map(d => d.textContent).join(" ／ "));
      for (const t of tasks.filter(t => t.status === "en_route")) {
        const elapsed = (t.route_simulated ? sim.clock_ms : state.clock_ms) - t.route_at;
        add(`#${t.id} · ${t.nurse} → ${t.location} · 預計抵達 ${seconds(t.approach_ms + t.empty_leg_ms - elapsed)}`);
      }
      add(...performanceRows(state).map(row => row.join(" ")));
      add(...state.nurse_metrics.staff.map(n => `${n.id} · ${n.assignments} 單 · 忙碌 ${seconds(n.busy_ms)}`));
    } else if (view === 7) {
      const c = state.controller;
      add(`GPIO · ${c?.gpio || "—"} · 最後輸入 ${c?.last_key?.source || ""} ${c?.last_key?.key || "—"}`,
        `Event Queue · pthread_mutex 保護佇列 · 入列 ${state.event_queue.enqueued} · 已處理 ${state.event_queue.processed}（含 TCP 與計時器）`);
      if (state.reaper_revealed) add(`死神 · ${c.mode} · 命中 ${c.hits} · ${c.result}`);
      tasks.filter(t => t.reception || t.priority < 2).forEach(highlight);
    } else {
      const players = [...active.filter(p => p.player), ...state.staff.filter(m => m.controlled)];
      players.forEach(p => mark(p.code || p.id));
      add(`本場角色 · 病患 ${active.filter(p => p.player).length} · 護理師 ${state.staff.filter(m => m.controlled).length}`);
      tasks.filter(t => t.claimed || t.source === "mobile").forEach(highlight);
      add(...state.staff.filter(m => m.kind === "nurse" && m.status !== "disabled").map(m =>
        `${m.id} · ${m.mode} ${m.display_id || ""} · ${m.status}`));
      $("#access").hidden = !state.authenticated || !state.demo;
      for (const button of $$("#access button")) {
        const flag = button.dataset.access;
        button.textContent = (flag === "guests" ? "訪客接管" : "掛號") + (state.access[flag] ? "・開" : "・關");
        button.setAttribute("aria-pressed", state.access[flag]);
      }
      $("#players").innerHTML = players.map(p => player(p.code || p.id, [p.display_id, p.mode].filter(Boolean).join(" "))).join(" ");
    }
    $("#join").hidden = view !== 8;
    for (const t of tasks.filter(t => t.status === "assigned" && (!t.auto_managed || t.controlled || t.delay_ack))) {
      const elapsed = t.auto_managed ? sim.clock_ms - t.assigned_sim : state.clock_ms - t.assigned_ms;
      add(`#${t.id} ${t.nurse} 接單期限 ${seconds(state.ack_timeout * 1000 - elapsed)}`);
    }
    $("#signals").innerHTML = (rows.length ? rows : ["等待符合條件的任務"]).map(row => `<p>${esc(row)}</p>`).join("");
    const newest = state.events[0]?.id || 0;
    if (timeline !== newest) {
      $("#live-events").innerHTML = state.events.map(e =>
        `<p data-kind="${e.kind}"><time>${new Date(e.time * 1000).toTimeString().slice(0, 8)}</time> ${esc(e.message)}</p>`).join("");
      if (view === 2 && timeline !== null && !matchMedia("(prefers-reduced-motion: reduce)").matches) {
        for (const e of state.events.filter(e => e.kind === "aging" && e.id > timeline)) {
          const id = e.message.split(" ")[0];
          const actor = $("#floor [data-case-actor='" + id + "']");
          actor?.animate([{filter: "brightness(1)"}, {filter: "brightness(1.8) drop-shadow(0 0 8px #ffc34e)"}, {filter: "brightness(1)"}],
            {duration: 850, iterations: 2});
        }
      }
      timeline = newest;
    }
  }
  $("#join").innerHTML = `<div class="codes">
    <div><strong>Public</strong><a id="public-link" hidden><img width="148" alt="Public 掛號"></a>
      <p id="public-status">公開入口不可用</p></div>
    <div><strong>LAN 備案</strong><a id="lan-link"><img width="148" alt="LAN 掛號" loading="lazy"></a></div>
    </div><div id="access" class="buttons" hidden><button data-access="registration"></button>
      <button data-access="guests"></button></div><small id="access-feedback"></small><div id="players"></div>`;
  $("#access").onclick = async e => {
    const flag = e.target.dataset.access;
    if (!flag || !state?.online) return;
    e.target.disabled = true;
    try {
      await request("/api/demo/access", { instance: state.instance, ...state.access, [flag]: !state.access[flag] });
      $("#access-feedback").textContent = "";
    } catch (error) { $("#access-feedback").textContent = error.message; }
    finally { e.target.disabled = false; }
  };
  async function refreshCodes() {
    if (view !== 8 || !root.classList.contains("presenting") || !state?.demo) return;
    const link = $("#public-link");
    try {
      const { url } = await request("/api/demo/public-url");
      if (!url) throw new Error();
      if (link.hidden || link.href !== url) {
        link.href = url;
        const img = $("img", link);
        img.src = "/api/demo/public-qr.svg?url=" + encodeURIComponent(url);
        await img.decode();
      }
      link.hidden = false;
      $("#public-status").hidden = true;
    } catch {
      link.hidden = true;
      $("#public-status").hidden = false;
    }
  }
  setInterval(refreshCodes, 4000);
  show(new URLSearchParams(location.search).has("presentation"));
  return update;
}
