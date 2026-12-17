import { $, $$, escapeHtml, patientStatus, request, taskStatus, taskWait } from "./shared.js";

const scenarios = [
  ["Normal Operation", "用手機掛號，觀察檢傷和叫號。", [".zone-entry", "#triage-slots", "#clinic-rooms"]],
  ["Priority Scheduling", "等診間釋出，對照實際叫號順序。", ["#clinic-queue", "#clinic-rooms"]],
  ["Bounded Aging", "對照 Level 5 的有效優先權和等待時間。", ["#clinic-queue", "#aging-summary"]],
  ["Emergency Preemption", "用手機 SOS、實體按鈴或畫面備援。", ["#tasks", "#suspended-tasks", "#events"]],
  ["Ambulance Arrival & ER", "按 B 或使用畫面備援。", ["#ambulance-bay", "#ambulance-reception", "#er-queue", "#er-slots"]],
  ["Resource Contention", "等急救床釋出，觀察下一位病患補位。", ["#er-slots", "#er-queue", "#or-slot", "#parking-slots"]],
  ["Observation & Deterioration", "觀察巡房，按 D 或使用畫面備援。", ["#observation-care", "#emergency-reports"]],
  ["Resource Load Indicator", "觸發突發到院，觀察負載及燈號。", ["#resource-load", "#congestion-led"]],
  ["Hardware Interaction", "使用實體鍵盤。", ["#floor"]],
];

const reasons = {
  ...taskWait,
  initialize: "等待準備情境。",
  clinic: "等待一般診間開始診療。",
  queue: "等待不同優先權的病患進入一般候診。",
  aging: "等待 Level 5 以 Priority 5 進入一般候診。",
  nurses: "仍有空閒護理師。",
  preemptible: "等待可安全搶占的工作。",
  er: "等待急救床使用中且有病患候床。",
  observation: "等待留觀床入住。",
  round: "等待巡房派工。",
  er_bay: "等待危急病患由護理師推往臥床候診。",
  load: "等待低負載。",
};
const prepareActions = new Set(["prepare", "replay", "system_reset"]);

export function createPresentation(refresh, focusCase) {
  const panel = $("#presentation");
  const form = $("#presentation-controls");
  const incidents = $("#presentation-incidents");
  const registration = $("#presentation-registration");
  const feedback = $("#presentation-feedback");
  const select = form.elements.stage;
  const seed = $("#simulation-controls").elements.seed;
  const speed = form.elements.presentation_speed;
  const play = $("#presentation-play");
  let state, monitor, pending, focused;
  let marked = [];
  let registrationLoaded = false;
  select.add(new Option("選擇情境", "0", true, true));
  select.options[0].disabled = true;
  scenarios.forEach(([name], index) => select.add(new Option(name, index + 1)));

  function status(message = "") {
    feedback.textContent = message;
    feedback.hidden = !message;
  }

  async function send(action, value = 0, event = "none") {
    if (pending || !state?.online || !state.authenticated) return;
    if (action !== "system_reset" && !seed.checkValidity()) {
      status("請在進階設定填入有效的 Random Seed。");
      return;
    }
    const { instance, scene, presentation, simulation, attendance } = state;
    const confirm = action === "system_reset" || (prepareActions.has(action) &&
      (simulation.running || attendance.phone_registered > 0));
    if (confirm && !window.confirm("這項操作會清除本場展示病例、手機測試病例與任務。確定繼續？")) {
      select.value = String(presentation.stage);
      return;
    }
    pending = action;
    status();
    update(state);
    try {
      await request("/api/demo/presentation", {
        action, stage: presentation.stage, scene, instance, value,
        seed: action === "system_reset" ? 42 : Number(seed.value), event, confirm,
      });
    } catch (error) {
      status(error.message);
    } finally {
      pending = undefined;
      await refresh();
    }
  }

  form.addEventListener("submit", event => {
    event.preventDefault();
    const action = event.submitter?.value;
    event.submitter?.blur();
    if (action) send(action === "run" && state.simulation.running ? "pause" : action);
  });
  select.addEventListener("change", () => {
    select.blur();
    send("prepare", Number(select.value));
  });
  speed.addEventListener("change", () => {
    speed.blur();
    send("speed", Number(speed.value));
  });
  incidents.addEventListener("submit", event => {
    event.preventDefault();
    const incident = event.submitter?.value;
    event.submitter?.blur();
    if (incident === "drain") send("arrivals", Number(!state.simulation.auto_arrivals));
    else if (incident) send("incident", incident === "crisis" ? state.presentation.result.patient_id : 0, incident);
  });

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
    const authorized = state.online && state.authenticated && scenario;
    panel.hidden = !state.demo;
    form.hidden = !authorized;
    $("#presentation-status").textContent = !state.online ? "離線" : prepareActions.has(pending) ? "Prepare・準備中" :
      !stage ? "選擇展示情境" : running ? "Running・展示中" : scenario.started ? "Paused・暫停" :
        scenario.ready ? "Ready・已就緒" : "Prepare・等待條件";
    if (!state.online) return;
    $("#presentation-details").hidden = !stage;
    if (!pending) select.value = String(stage ?? 0);
    speed.value = String(state.simulation.speed);
    select.disabled = Boolean(pending);
    speed.disabled = Boolean(pending) || !stage;
    play.textContent = running ? "暫停" : scenario?.started ? "繼續" : "開始展示";
    play.disabled = Boolean(pending) || !stage || (!running && !scenario.ready);
    form.querySelector('[value="replay"]').disabled = Boolean(pending) || !stage;
    form.querySelector('[value="system_reset"]').disabled = Boolean(pending);
    registration.hidden = !stage;
    const description = scenarios[stage - 1];
    $("#presentation-current").textContent = description ? `・${description[0]}` : "";
    let selectors = [];
    if (description) {
      const [, hint, anchors] = description;
      selectors = [...anchors];
      $("#presentation-action").textContent = hint;
      const result = scenario.result;
      const report = [];
      if (scenario.waiting) report.push(reasons[scenario.waiting] || scenario.waiting);
      else if (!scenario.started) report.push("初始條件已成立");
      if (result.patient_id) {
        report.push(`${result.patient_code}（ID ${result.patient_id}）・${patientStatus[result.patient_stage]}`);
        selectors.push(`[data-patient="${result.patient_code}"]`);
      }
      if (result.task_id) report.push(`任務 #${result.task_id}・${taskStatus[result.task_stage]}`);
      if (result.nurse) selectors.push(`[data-nurse="N${String(result.nurse).padStart(2, "0")}"]`);
      if (result.trolley) selectors.push(`[data-trolley="T${String(result.trolley).padStart(2, "0")}"]`);
      if (result.preempted_task) report.push(`搶占任務 #${result.preempted_task}`);
      if (result.effective_priority) report.push(`Priority ${result.effective_priority}・等待 ${Math.floor(result.wait_ms / 1000)} 秒`);
      if (stage === 8 && state.resource_load) report.push(`Load Score ${state.resource_load.score.toFixed(1)}%・${state.resource_load.state}`);
      $("#presentation-result").textContent = report.join(" · ");
      if (stage === 1 && result.patient_code?.startsWith("P") && focused !== result.patient_id) {
        focused = result.patient_id;
        focusCase(result.patient_code);
      }
    }
    for (const node of marked) node.classList.remove("scenario-highlight");
    marked = selectors.flatMap(selector => $$(selector));
    for (const node of marked) node.classList.add("scenario-highlight");

    incidents.hidden = !authorized || ![4, 5, 7, 8].includes(stage);
    for (const button of $$("button", incidents)) {
      button.hidden = Number(button.dataset.stage) !== stage;
      button.disabled = Boolean(pending) || (!running && (button.value !== "drain" || !scenario?.started)) ||
        (button.value === "crisis" && !["bed", "recovery"].includes(scenario?.result?.patient_stage));
      if (button.value === "drain")
        button.textContent = state.simulation.auto_arrivals ? "關閉自動到院" : "恢復自動到院";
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
