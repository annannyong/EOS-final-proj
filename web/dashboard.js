import {
  $, $$, escapeHtml, kindName, locationName, notice, patientStatus, pill, request, stream, taskStatus, transportPhase, urgentKind,
} from "./shared.js";
import { createFloor } from "./floor.js";

const floor = createFloor();
const login = $("#simulation-login");
const controls = $("#simulation-controls");
const sourceNames = { mobile: "手機", gpio: "GPIO", demo_bell: "模擬按鈴", simulation: "系統", scenario: "情境", staff: "院內派工" };
const eventNames = {
  gpio: "GPIO", demo: "按鈴", ambulance: "救護車", preempt: "搶占",
  timeout: "逾時", surge: "同時求助", simulation: "模擬", support: "支援", bed_pressure: "床位",
};
let lastState;
let configKey;
let pending = false;

function roomMarkup(state, byId, alertsAt) {
  const resources = new Map([...state.rooms, ...state.resources].map(room => [room.location, room]));
  const patientCode = patient => escapeHtml(patient.code);
  for (const room of $$("[data-location]", $("#floor"))) {
    const code = room.dataset.location;
    const alerts = alertsAt(code);
    const info = $(".room-info", room);
    room.classList.toggle("emergency", alerts.length > 0);
    const alertHtml = alerts.slice(0, 2).map(task =>
      `<div class="callout" data-alert="${task.id}">${task.patient ? `${escapeHtml(task.patient)} 求助` : "現場求助"}｜<span class="alert-stage">${displayStage(task)}</span></div>`).join("");
    if (code === "A") {
      const waiting = state.patients.filter(p => p.location === code && p.status !== "discharged");
      info.innerHTML = `<p>${waiting.length} 位等候</p>${alertHtml}`;
    } else if (code === "NS") {
      const free = state.staff.filter(s => s.kind === "nurse" && s.status === "available").length;
      info.textContent = `${free} 位護理師可派工`;
    } else if (code === "TRIAGE") {
      info.textContent = `${state.patients.filter(p => p.status === "triage").length} 位待檢傷`;
    } else {
      const resource = resources.get(code);
      const patient = byId.get(resource.patient_id);
      const status = patient?.status === "called"
        ? `${resource.doctor} 已叫號，等待 ${patientCode(patient)} 到達`
        : patient ? ["wait_bed", "bed_reserved"].includes(patient.status)
          ? `${patientCode(patient)}｜${patientStatus[patient.status]}`
          : `${resource.doctor} 正在診療 ${patientCode(patient)}` :
          code.startsWith("R") ? `${resource.doctor}｜可用` : "待命";
      room.classList.toggle("busy", Boolean(patient));
      info.innerHTML = `<p>${status}</p>${alertHtml}`;
    }
  }
  $("#ambulance-bay").classList.toggle("receiving",
    state.patients.some(p => p.ambulance && p.status === "triage"));

  $("#parking-slots").innerHTML = state.trolleys.map(cart =>
    `<span data-parking-slot="${cart.id}" class="${cart.status}">${cart.id}</span>`).join("");
  $("#beds").innerHTML = state.beds.map(({ location, patient_id, status }) => {
    const patient = byId.get(patient_id);
    const alert = alertsAt(location).length > 0;
    return `<div data-bed="${location}" data-status="${status}" class="bed ${status} ${alert ? "emergency" : ""}">
      <strong>${location}</strong><small>${patient ? `${status === "occupied" ? "已入住" : "已預留"} · ${patientCode(patient)}` : "可用"}${alert ? "・求助" : ""}</small></div>`;
  }).join("");
}

function displayStage(task) {
  if (task.kind === "triage") return "檢傷中";
  if (task.kind === "transport") return (task.waiting_for_trolley ? "等待推床" :
    transportPhase[floor.transportStage(task.nurse) || task.phase]) || taskStatus[task.status];
  return task.status === "en_route" && floor.stage(task.nurse) === "at_door"
    ? "等待醫護確認抵達" : taskStatus[task.status];
}

function taskCard(task) {
  const source = sourceNames[task.source];
  const label = task.manual ? `${source}・人工接管` :
    task.auto_managed ? `${source}・自動執行` : source;
  return `<article data-task="${task.id}" class="${urgentKind(task.kind) ? "urgent" : ""}">
      <div class="task-title"><h4>${task.patient ? `${escapeHtml(task.patient)}｜` : ""}${kindName[task.kind]}</h4><small>${label}</small></div>
      <p>${locationName(task.location)}${task.destination ? ` → ${task.destination}` : ""}｜${task.nurse || "等待護理人力"}${task.reassignments ? `｜改派 ${task.reassignments} 次` : ""}</p>
      <div class="task-stage">${pill(displayStage(task), urgentKind(task.kind) ? "alert" : "warn")}</div>
    </article>`;
}

function scheduleMarkup(state) {
  const tasks = [...state.tasks].sort((a, b) => a.priority - b.priority || a.id - b.id);
  const ready = tasks.filter(task => task.status === "queued");
  const assigned = tasks.filter(task => task.status !== "queued");
  const beds = state.patients.filter(p => p.status === "wait_bed").sort((a, b) => a.bed_order - b.bed_order);
  const rooms = state.patients.filter(p => p.status === "waiting").sort((a, b) => a.level - b.level || a.id - b.id);
  function group(id, name, items, empty) {
    return `<section id="${id}" class="task-group"><h3>${name}<span>${items.length}</span></h3>
      ${items.join("") || `<p class="muted">${empty}</p>`}</section>`;
  }
  $("#task-count").textContent = state.tasks.length;
  $("#tasks").innerHTML = group("ready-queue", "Ready Queue", ready.map(taskCard), "目前沒有等待派工的任務") +
    group("running-tasks", "進行中／待接單", assigned.map(taskCard), "目前沒有已指派的任務") +
    group("waiting-resources", "等待資源", [
      ...ready.filter(t => t.waiting_for_trolley).map(t =>
        `<p class="resource-wait">${t.patient} <span>等待推床 · ${t.destination}</span></p>`),
      ...beds.map(p => `<p class="resource-wait">${escapeHtml(p.code)} <span>等待觀察病床</span></p>`),
      ...rooms.map(p => `<p class="resource-wait">${escapeHtml(p.code)} <span>${p.ambulance ? "等待急救室" : "等待診間"}</span></p>`),
    ], "目前沒有等待診間或病床的案件");

  $("#events").innerHTML = state.events.map(event => {
    const time = new Date(event.time * 1000).toLocaleTimeString("zh-TW", { hour12: false });
    return `<li><time>${time}</time>${eventNames[event.kind] ?
      `<span class="event-kind ${["timeout", "preempt", "gpio", "ambulance"].includes(event.kind) ? "priority" : ""}">${eventNames[event.kind]}</span>` : ""
    }<span>${escapeHtml(event.message)}</span></li>`;
  }).join("") || '<li class="muted">目前沒有事件</li>';
}

function monitoring(state) {
  const urgent = state.tasks.filter(task => urgentKind(task.kind));
  const freeBeds = state.beds.filter(b => !b.patient_id).length;
  const waiting = state.patients.filter(p => ["triage", "triaging", "waiting", "called"].includes(p.status)).length;
  const busyRooms = state.rooms.filter(room => room.patient_id).length;
  const busyNurses = state.staff.filter(s => s.kind === "nurse" && s.status !== "available").length;
  const busyDoctors = state.staff.filter(s => s.id.startsWith("D") && s.status === "busy").length;
  $("#metrics").innerHTML = [
    ["等待檢傷／候診", waiting], ["使用中診間", `${busyRooms} / ${state.rooms.length}`],
    ["系統產生病患", state.attendance.system_generated], ["手機掛號病患", state.attendance.phone_registered],
    ["進行中求助", urgent.length], ["可用床位", `${freeBeds} / ${state.beds.length}`],
  ].map(([label, count]) => `<div class="metric">${label}<strong>${count}</strong></div>`).join("");
  $("#walk-speed").textContent = `步行動畫 ${state.walk_ms / 1000} 秒`;
  $("#resources").innerHTML = [
    ["醫師", busyDoctors, state.staff.filter(s => s.id.startsWith("D")).length],
    ["護理師", busyNurses, state.staff.filter(s => s.kind === "nurse").length],
    ["觀察病床", state.beds.length - freeBeds, state.beds.length],
    ["移動式推床", state.trolleys.filter(t => t.status !== "available").length, state.trolleys.length],
  ].map(([name, used, capacity]) => `<div class="resource"><span>${name}</span>
    <meter aria-label="${name}使用率" min="0" max="${capacity}" value="${used}">${used}/${capacity}</meter>
    <strong>${used}/${capacity} <small>${Math.round(100 * used / capacity)}%</small></strong></div>`).join("");
  const stats = state.statistics;
  const average = (sum, count) => count ? `${(sum / count / 1000).toFixed(1)} 秒` : "—";
  $("#statistics").innerHTML = [
    ["平均候診時間", average(stats.wait_ms, stats.wait_count)],
    ["緊急求助平均回應", average(stats.response_ms, stats.response_count)],
    ["完成病患數", stats.completed], ["搶占次數", stats.preempted], ["逾時改派次數", stats.reassigned],
  ].map(([label, count]) => `<div><dt>${label}</dt><dd>${count}</dd></div>`).join("");
}

function renderTimeline(state) {
  const end = state.clock_ms;
  const recent = state.history.filter(task => task.finished_ms > end - 120000);
  const tasks = [...state.tasks.slice(0, 8), ...recent.slice(0, 6)];
  if (!tasks.length) {
    $("#timeline").innerHTML = '<p class="muted">目前沒有任務可顯示</p>';
    return;
  }
  const start = Math.max(end - 120000, Math.min(end - 15000, ...tasks.map(task => task.created_ms)));
  const offset = time => Math.max(0, Math.min(100, 100 * (time - start) / (end - start)));
  const plot = (from, to, name, phase) => {
    if (from < 0 || to <= from || to < start) return "";
    const label = `${name} ${((to - from) / 1000).toFixed(1)} 秒`;
    return `<span class="${phase}" title="${label}" aria-label="${label}" style="--from:${offset(from)}%;--length:${offset(to) - offset(from)}%"></span>`;
  };
  const rows = tasks.map(task => {
    const accepted = task.accepted_ms, arrived = task.arrived_ms;
    const label = `${task.nurse || "待派工"} · #${task.id}`;
    return `<div class="timeline-row" data-timeline-task="${task.id}"><div class="timeline-label">
        <strong>${label}</strong><small>${task.patient || kindName[task.kind]}</small></div>
      <div class="track">${plot(task.created_ms, accepted < 0 ? end : accepted, "排隊／待接單", "queue")}${
        plot(accepted, arrived < 0 ? end : arrived, "前往", "travel")}${
        plot(arrived, task.finished_ms < 0 ? end : task.finished_ms, "處理", "care")}</div></div>`;
  }).join("");
  $("#timeline").innerHTML = `<div class="timeline-axis"><span>${Math.ceil((end - start) / 1000)} 秒前</span><span>現在</span></div>${rows}`;
}

function updateSimulation(state) {
  $("#simulation").hidden = !state.demo;
  $("#simulation-link").hidden = !state.demo;
  login.hidden = state.authenticated;
  controls.hidden = !state.authenticated;
  const sim = state.simulation;
  $("#simulation-status").textContent = !state.online ? "C Core 離線" : !sim.configured ? "尚未建立" :
    `${sim.running ? "執行中" : "已暫停"} · ${sim.spawned} 位到院`;
  if (sim) {
    const key = `${sim.seed}:${sim.initial}:${sim.interval}:${sim.speed}`;
    if (key !== configKey) {
      configKey = key;
      for (const name of ["seed", "initial", "interval", "speed"])
        controls.elements[name].value = sim[name];
    }
  }
  for (const button of $$("button", controls)) {
    const needsScene = button.name === "event" || ["pause", "configure"].includes(button.value);
    button.disabled = pending || !state.online || (needsScene && !sim?.configured) ||
      (button.value === "start" && Boolean(sim?.running)) || (button.value === "pause" && !sim?.running);
  }
}

function render(state) {
  lastState = state;
  updateSimulation(state);
  if (!state.online) {
    $("#metrics").setAttribute("aria-label", "上次同步的急診概況");
    floor.update(state);
    return;
  }
  $("#metrics").setAttribute("aria-label", "急診概況");
  floor.update(state);
  const byId = new Map(state.patients.map(p => [p.id, p]));
  const urgent = state.tasks.filter(task => urgentKind(task.kind));
  roomMarkup(state, byId, location => urgent.filter(task => task.location === location));
  monitoring(state);
  scheduleMarkup(state);
  renderTimeline(state);
}

const feed = stream("dashboard", render, undefined, transport => {
  const labels = { connecting: "WebSocket 連線中", online: "WebSocket 已連線", offline: "WebSocket 重連中" };
  $("#transport").textContent = labels[transport];
  $("#transport").classList.toggle("warn", transport !== "online");
});

login.addEventListener("submit", async event => {
  event.preventDefault();
  try {
    await request("/api/staff/login", Object.fromEntries(new FormData(login)));
    notice();
    login.reset();
    await feed.start();
  } catch (error) {
    notice(error.message, true);
  }
});

controls.addEventListener("submit", async event => {
  event.preventDefault();
  if (pending || !event.submitter) return;
  const data = Object.fromEntries(new FormData(controls, event.submitter));
  const action = data.event ? "event" : data.action;
  pending = true;
  updateSimulation(lastState);
  const feedback = $("#simulation-feedback");
  feedback.hidden = true;
  try {
    await request("/api/demo/simulation", { ...data, action });
    await feed.refresh();
  } catch (error) {
    feedback.textContent = error.message;
    feedback.hidden = false;
  } finally {
    pending = false;
    updateSimulation(lastState);
  }
});

feed.start();
