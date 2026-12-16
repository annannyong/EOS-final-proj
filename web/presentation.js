import { $, $$, escapeHtml, patientStatus, request, taskStatus, taskWait } from "./shared.js";

const scenarios = [
  ["正常急診運作", "六位不同等級的背景病患", "開始後用手機掛號，請 Staff 檢傷。", "檢傷區、診間與 Patient", "正常檢傷、叫號、看診與離院。", ["#triage-slots", "#clinic-rooms"]],
  ["Priority Scheduling", "由正常檢傷與診療占用開放診間，其他等級等待。", "等任一診間自然釋放。", "一般候診佇列、診間", "依有效優先權及等待時間叫號。", ["#clinic-queue", "#clinic-rooms"]],
  ["Bounded Aging", "一般診間先由正常病患使用。Level 5 較早到院。", "觀察候診秒數與等級變化。", "一般候診佇列", "Level 5 最多升至 Priority 3，Level 2 仍優先。", ["#clinic-queue", "#aging-summary"]],
  ["Emergency Preemption", "依啟用護理師數量準備一般帶位。", "用手機 SOS、實體按鈴或 Staff 備援。", "護理任務、暫停佇列、事件紀錄", "全員忙碌時，由核心判斷能否安全搶占，完成後恢復原任務。", ["#tasks", "#suspended-tasks", "#events"]],
  ["Ambulance Arrival & ER", "救護車入口等待可用推床及護理師。", "按 4×4 的 B、PC 的 B 或按救護車抵達。", "救護車入口、推床、急救佇列", "護理師取床與交接，在入口檢傷後依 Level 推送。", ["#ambulance-bay", "#ambulance-reception", "#er-queue", "#er-slots"]],
  ["Resource Contention", "多位需急救的病患按正常接駁與檢傷到院。", "讓接駁完成，觀察滿床與下一位補位。", "ER、OR、推床與候床", "同一項資源只分配一次。ER 滿載且有人等待時立即紅燈。", ["#er-slots", "#er-queue", "#or-slot", "#parking-slots"]],
  ["Observation & Deterioration", "使用既有留觀病患，或安排新病患經正常診療入住。", "安排巡房、複診或緊急評估，亦可按 D。", "留觀床、主責醫師、照護歷史", "依評估結果安排複診或進一步急救。", ["#observation-care", "#emergency-reports"]],
  ["Hospital Resource Load Indicator", "保留全院負載與正常到院。", "增加到院、測試突發，到院可恢復或選擇 Drain。", "實體 LED、即時資源負載、候診壓力", "顏色由 C Core 負載門檻與遲滯決定。", ["#resource-load", "#congestion-led"]],
  ["Hardware Interaction", "保留正常醫療流程與實體裝置連線。", "依操作員流程使用已連接的鍵盤。", "急診平面圖與真實事件", "各裝置同步顯示 C Core 的處理結果。", ["#floor"]],
];

const reasons = {
  ...taskWait,
  initialize: "請初始化情境或沿用目前系統。",
  clinic: "等待啟用的一般診間被正常照護占用。",
  queue: "等待至少兩位病患完成檢傷並進入一般候診。",
  aging: "等待 Level 5 病患進入一般候診。",
  nurses: "目前有空閒護理師，緊急任務可直接派工。",
  preemptible: "目前沒有可安全搶占的任務。",
  er: "等待急救床滿載且出現需要同一資源的病患。",
  observation: "等待留觀床入住。",
  safety_parking: "等待護理師完成空床安全暫放。",
  ambulance_bay: "等候臥床候診位與轉送。",
};

export function createPresentation(refresh) {
  const panel = $("#presentation");
  const form = $("#presentation-controls");
  const incidents = $("#presentation-incidents");
  const registration = $("#presentation-registration");
  const feedback = $("#presentation-feedback");
  const select = form.elements.stage;
  const seed = form.elements.presentation_seed;
  const speed = form.elements.presentation_speed;
  const interval = form.elements.presentation_interval;
  const arrivals = form.elements.presentation_arrivals;
  let state, monitor, lastConfig, patientOptions, marked = [];
  let pending = false;
  let registrationLoaded = false;
  select.add(new Option("選擇展示情境", "0", true, true));
  select.options[0].disabled = true;
  scenarios.forEach(([name], index) => select.add(new Option(`${index + 1}・${name}`, index + 1)));

  function status(message = "") {
    feedback.textContent = message;
    feedback.hidden = !message;
  }

  async function send(action, value = 0, event = "none") {
    if (pending || !state?.online || !state.authenticated || !form.reportValidity()) return;
    const { instance, scene, presentation } = state;
    pending = true;
    status();
    try {
      await request("/api/demo/presentation", {
        action, stage: presentation.stage, scene, instance, value, seed: Number(seed.value), event,
      });
    } catch (error) {
      status(error.message);
    } finally {
      pending = false;
      await refresh();
    }
  }

  form.addEventListener("submit", event => {
    event.preventDefault();
    const { value: action } = event.submitter || {};
    const stage = state?.presentation?.stage;
    event.submitter?.blur();
    if (action === "previous" || action === "next") send("select", stage + (action === "next" ? 1 : -1));
    else if (action) send(action);
  });
  function control(select, action, value) {
    select.addEventListener("change", () => {
      select.blur();
      send(action, value());
    });
  }
  control(select, "select", () => Number(select.value));
  control(speed, "speed", () => Number(speed.value));
  control(interval, "interval", () => Number(interval.value));
  control(arrivals, "arrivals", () => Number(arrivals.checked));
  incidents.addEventListener("submit", event => {
    event.preventDefault();
    const button = event.submitter;
    if (!button) return;
    button.blur();
    if (button.value === "faster" || button.value === "normal") send("interval", button.value === "faster" ? 3 : 10);
    else send("incident", Number(incidents.elements.patient.value), button.value);
  });
  $("#presentation-jump").addEventListener("click", () => marked[0]?.scrollIntoView({ block: "center" }));

  registration.addEventListener("toggle", async () => {
    if (!registration.open || registrationLoaded) return;
    try {
      const { url } = await request("/api/demo/patient-url");
      const link = $("#presentation-patient-url");
      link.href = url;
      link.textContent = url;
      registrationLoaded = true;
    } catch (error) {
      $("#presentation-qr-error").textContent = error.message;
      $("#presentation-qr-error").hidden = false;
    }
  });

  function update(next) {
    state = next;
    const scenario = state.presentation;
    const stage = scenario?.stage;
    const running = state.simulation?.running;
    const configured = state.simulation?.configured;
    const authorized = state.online && state.authenticated && scenario;
    panel.hidden = !state.demo;
    $("#presentation-login").hidden = state.authenticated;
    form.hidden = !authorized;
    $("#presentation-status").textContent = !state.online ? "離線" : !stage ? "請選擇情境" :
      running ? (scenario.ready ? "Running・就緒" : "Running・等待條件") :
      scenario.ready ? "Ready・暫停" : scenario.initialized ? "Prepare・暫停" : "Paused";
    if (!state.online) return;
    $("#presentation-details").hidden = !stage;
    select.value = String(stage ?? 0);
    const config = `${state.scene}:${state.simulation.seed}`;
    if (lastConfig !== config) {
      lastConfig = config;
      seed.value = configured ? state.simulation.seed : 42;
    }
    if (document.activeElement !== interval) interval.value = configured ? state.simulation.interval : 10;
    speed.value = configured ? state.simulation.speed : 1;
    arrivals.checked = state.simulation.auto_arrivals !== false;
    speed.disabled = interval.disabled = arrivals.disabled = !stage || !configured;
    for (const button of $$("button", form)) {
      button.disabled = (button.value !== "reset_all" && !stage) ||
        (button.value === "pause" && !running) || (button.value === "run" && running) ||
        (button.value === "previous" && stage === 1) || (button.value === "next" && stage === scenarios.length);
    }
    registration.hidden = !stage;
    const description = scenarios[stage - 1];
    let selectors = [];
    if (description) {
      const [name, conditions, action, location, expected, anchors] = description;
      selectors = [...anchors];
      $("#presentation-current").textContent = `${stage}・${name}`;
      $("#presentation-conditions").textContent = stage === 3 ?
        `${conditions} Aging 間隔 ${state.simulation.aging_interval} 秒。` : conditions;
      $("#presentation-action").textContent = action;
      $("#presentation-location").textContent = location;
      $("#presentation-expected").textContent = expected;
      const result = scenario.result;
      const report = [];
      if (scenario.waiting) report.push(reasons[scenario.waiting] || scenario.waiting);
      if (result.patient_id) report.push(`${result.patient_code}（ID ${result.patient_id}）・${patientStatus[result.patient_stage]}`);
      if (result.task_id) report.push(`任務 #${result.task_id}・${taskStatus[result.task_stage]}`);
      if (result.nurse) {
        const nurse = `N${String(result.nurse).padStart(2, "0")}`;
        report.push(nurse);
        selectors.push(`[data-nurse="${nurse}"]`);
      }
      if (result.trolley) {
        const trolley = `T${String(result.trolley).padStart(2, "0")}`;
        report.push(trolley);
        selectors.push(`[data-trolley="${trolley}"]`);
      }
      if (result.preempted_task) report.push(`搶占任務 #${result.preempted_task}`);
      if (result.reassignments) report.push(`改派 ${result.reassignments} 次`);
      if (result.response_ms >= 0) report.push(`反應 ${(result.response_ms / 1000).toFixed(1)} 秒`);
      if (result.effective_priority) report.push(`Priority ${result.effective_priority}・等待 ${Math.floor(result.wait_ms / 1000)} 秒`);
      if (stage === 8 && state.resource_load) report.push(`Load Score ${state.resource_load.score.toFixed(1)}%・${state.resource_load.state}`);
      $("#presentation-result").textContent = report.join(" · ") || "目前條件就緒";
      const focus = $("#presentation-case");
      focus.hidden = !state.patients.some(p => p.id === result.patient_id && p.status !== "discharged");
      focus.dataset.selectCase = result.patient_code || "";
    }
    for (const node of marked) node.classList.remove("scenario-highlight");
    marked = selectors.flatMap(selector => $$(selector));
    for (const node of marked) node.classList.add("scenario-highlight");

    const patients = state.patients.filter(p => ["bed", "recovery"].includes(p.status));
    incidents.hidden = !authorized || !configured || ![4, 5, 7, 8].includes(stage);
    $("#presentation-observation").hidden = stage !== 7;
    const optionsKey = patients.map(p => p.id).join(",");
    if (optionsKey !== patientOptions) {
      patientOptions = optionsKey;
      const patient = incidents.elements.patient;
      const current = patient.value;
      patient.replaceChildren(...patients.map(p => new Option(`${p.code}｜${p.location}`, p.id)));
      if (patients.some(p => String(p.id) === current)) patient.value = current;
    }
    for (const button of $$("button", incidents)) {
      button.hidden = Number(button.dataset.stage) !== stage;
      button.disabled = stage === 7 && !patients.length;
    }

    if (state.reaper_revealed && state.reaper_monitor) {
      if (!monitor) {
        monitor = document.createElement("section");
        monitor.className = "panel clinic-schedule";
        monitor.id = "reaper-monitor";
        monitor.setAttribute("aria-labelledby", "reaper-monitor-title");
        monitor.innerHTML = `<div class="panel-heading"><h2 id="reaper-monitor-title">Reaper Event Monitor</h2></div>
          <dl class="load-metrics"></dl><ol class="event-list"></ol>`;
        $(".activity").prepend(monitor);
      }
      const c = state.controller;
      const info = state.reaper_monitor;
      const mode = { manual: "手動", patrol: "巡遊", tracking: "追蹤" };
      const clock = seconds => new Date(seconds * 1000).toLocaleTimeString("zh-TW");
      const target = state.patients.find(p => p.id === c.target);
      const metrics = [
        ["首次召喚", clock(info.summoned_at)],
        ["控制模式", c.visible ? mode[c.mode] : "已隱藏"],
        ["追蹤目標", target ? `${target.code}（ID ${target.id}）` : "—"],
        ["揮刀／命中", `${c.attacks}／${c.hits}`],
        ["已觸發／已完成評估", `${c.deteriorations}／${c.completed}`],
        ["平均護理反應", c.responded ? `${(c.response_ms / c.responded / 1000).toFixed(1)} 秒` : "—"],
      ];
      $("dl", monitor).innerHTML = metrics.map(([label, value]) =>
        `<div><dt>${escapeHtml(label)}</dt><dd>${escapeHtml(value)}</dd></div>`).join("");
      $("ol", monitor).innerHTML = info.events.map(e => `<li><time>${clock(e.time)}</time>
        <span>${escapeHtml(e.message)}${e.patient_id ? ` · 病患 ID ${e.patient_id}` : ""}</span></li>`).join("");
    } else if (monitor) {
      monitor.remove();
      monitor = undefined;
    }
  }

  return { update };
}

export function renderResourceLoad(state) {
  const panel = $("#resource-load");
  if (!state.online) {
    if (!panel.hidden) $("#resource-load-status").textContent = "離線・顯示上次同步的負載";
    return;
  }
  const load = state.resource_load;
  panel.hidden = !load;
  if (!load) return;
  const percentage = fraction => `${(fraction * 100).toFixed(1)}%`;
  const score = $("#resource-load-score");
  score.textContent = `Load Score ${load.score.toFixed(1)}% · LED ${load.state}`;
  score.dataset.state = load.state;
  const names = { nurses: "護理師", rooms: "一般診間", er: "急救床", beds: "留觀床", trolleys: "推床" };
  $("#resource-load-metrics").innerHTML = Object.entries(load.resources).map(([key, item]) =>
    `<div><strong>${names[key]}</strong><span>${item.used}／${item.enabled} · ${percentage(item.utilization)}</span></div>`).join("");
  $("#resource-load-queue").textContent = `候診 ${load.queue} 人 · 最久 ${Math.floor(load.oldest_wait_ms / 1000)} 秒 · 壓力 ${load.queue_pressure.toFixed(1)}%`;
  const reasons = [];
  if (load.critical_waiting) reasons.push("急救資源不足，立即紅燈");
  if (load.score_state !== "GREEN") reasons.push(`綜合負載達 ${load.score_state} 門檻`);
  if (load.queue_state !== "GREEN") reasons.push(`候診人數達 ${load.queue_state} 門檻`);
  if (load.hysteresis_remaining_ms > 0)
    reasons.push(`候選 ${load.pending_state}，維持 ${Math.ceil(load.hysteresis_remaining_ms / 1000)} 秒後切換`);
  $("#resource-load-status").textContent = reasons.join(" · ") || "正常負載";
  const alert = $("#resource-load-alert");
  alert.hidden = !load.er_full;
  alert.textContent = load.critical_waiting ? `急救床滿載，${load.critical_waiting} 人等待急救床` : "急救床滿載";
}
