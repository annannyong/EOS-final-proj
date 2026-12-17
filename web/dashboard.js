import {
  $, $$, createCalls, careEvent, conditionStatus, doctorDuty, escapeHtml, kindName, locationName, notice, patientStatus, pill, request, stream,
  surgeryUrgency, taskStatus, taskWait,
  transportPhase, urgentKind, stretcherWait,
} from "./shared.js";
import { createViews } from "./views.js";
import { createFloor } from "./floor.js";
import { createController } from "./controller.js";
import { createPresentation, renderResourceLoad } from "./presentation.js";

import { createCaseView } from "./case-view.js";

const calls = createCalls();
const floor = createFloor();
const caseView = createCaseView(floor);
const devMode = new URLSearchParams(location.search).get("developer") === "1";
const controller = createController(devMode);
const presentation = createPresentation(() => feed.refresh(), caseView.focus);
const views = createViews(caseView, performanceRows);
const login = $("#simulation-login");
const controls = $("#simulation-controls");
const resourcesForm = $("#resource-controls");
const emergencyForm = $("#emergency-controls");
const careSettings = $("#care-settings");
const careScenario = $("#care-scenario");
let careSettingsKey;
let careChoicesKey;
let capacityKey;
let emergencyChoices;
const sourceNames = { mobile: "手機", gpio: "GPIO", demo_bell: "模擬按鈴", simulation: "系統", scenario: "情境",
  staff: "院內派工", dashboard: "大螢幕", reaper: "死神展示", controller: "展示控制器" };
const eventNames = {
  gpio: "GPIO", controller: "控制器", demo: "按鈴", ambulance: "救護車", preempt: "搶占",
  timeout: "逾時", surge: "同時求助", simulation: "模擬", support: "支援", bed_pressure: "床位",
};
let lastState;
let lastArrivalSetting;
let configKey;
let agingInterval;
let pending = false;

function roomMarkup(state, byId, alertsAt) {
  const resources = new Map([...state.rooms, ...state.resources].map(room => [room.location, room]));
  const patientCode = patient => escapeHtml(patient.code);
  for (const room of $$("[data-location]", $("#floor"))) {
    const code = room.dataset.location;
    const alerts = code === "ER" ? [...alertsAt("ER01"), ...alertsAt("ER02")] :
      code === "OR" ? alertsAt("OR01") : alertsAt(code);
    const info = $(".room-info", room);
    room.classList.toggle("emergency", alerts.length > 0 ||
      (code === "ER" && resources.get("ER")?.status === "busy"));
    const alertHtml = alerts.slice(0, 2).map(task =>
      `<div class="callout" data-alert="${task.id}">${task.patient ? `${escapeHtml(task.patient)} 求助` : "現場求助"}｜<span class="alert-stage">${displayStage(task)}</span></div>`).join("");
    if (code === "A") {
      const waiting = state.patients.filter(p => p.location === code && p.status !== "discharged");
      info.innerHTML = `<p>${waiting.length} 位等候</p>${alertHtml}`;
    } else if (code === "NS") {
      const free = state.staff.filter(s => s.kind === "nurse" && s.status === "available").length;
      info.textContent = `${free} 位護理師可派工`;
    } else if (code === "TRIAGE") {
      info.textContent = `${state.patients.filter(p => p.status === "triage").length} 位在候診區等叫號`;
    } else {
      const resource = resources.get(code === "OR" ? "OR01" : code);
      const patient = byId.get(resource.patient_id);
      const status = code === "ER" ? "兩床分開管理" : code === "OR" && patient ? `${patientCode(patient)}｜${patientStatus[patient.status]}` :
        resource.enabled === false ? "停用" : patient?.status === "called" ? `${resource.doctor} 已叫號，等待 ${patientCode(patient)} 到達`
        : patient ? ["wait_bed", "bed_reserved"].includes(patient.status)
          ? `${patientCode(patient)}｜${patientStatus[patient.status]}`
          : `${resource.doctor} 正在診療 ${patientCode(patient)}` :
          code.startsWith("R") ? `${resource.doctor}｜可用` : "待命";
      room.classList.toggle("busy", Boolean(patient));
      info.innerHTML = `<p>${status}</p>${alertHtml}`;
    }
  }
  const roomStates = { available: "可用", disabled: "停用", reserved: "已預留", occupied: "已抵達",
    resuscitating: "急救中", surgery: "手術中" };
  const fixedBed = room => `<div data-care-slot="${room.location}" data-status="${room.status}" class="${room.status}">
    <i aria-hidden="true"></i><b>${room.location}</b><small>${roomStates[room.status]}</small></div>`;
  $("#er-slots").innerHTML = state.resources.filter(room => /^ER0[12]$/.test(room.location)).map(fixedBed).join("");
  $("#or-slot").innerHTML = state.resources.filter(room => room.location === "OR01").map(fixedBed).join("");
  $("#waiting-bays").innerHTML = state.waiting_bays.map((bay, i) => `<div data-waiting-bay="${bay.location}"
    class="bay-slot ${bay.status}" style="--bay-column:${i % 5};--bay-row:${Math.floor(i / 5)}">
    <b>${bay.location}</b><small>${{ available: "空位", reserved: "預留", occupied: "占用", emergency: "緊急" }[bay.status]}</small></div>`).join("");
  $("#triage-slots").innerHTML = state.triage_stations.map(station =>
    `<div data-care-slot="${station.location}" class="${station.status}"><b>${station.location}</b><small>${station.patient || "—"}</small></div>`).join("");

  $("#ambulance-bay").classList.toggle("receiving",
    state.patients.some(p => p.ambulance && p.status === "triage"));

  $("#parking-slots").innerHTML = state.trolleys.map(cart =>
    `<span data-parking-slot="${cart.id}" class="${cart.status}">${cart.id}</span>`).join("");
  $("#beds").innerHTML = state.beds.map(({ location, patient_id, status }) => {
    const patient = byId.get(patient_id);
    const alert = alertsAt(location).length > 0 || patient?.condition_status === "critical";
    return `<div data-bed="${location}" data-status="${status}" class="bed ${status} ${alert ? "emergency" : ""}">
      <strong>${location}</strong><small>${patient ? `${status === "occupied" ? "已入住" : "已預留"} · ${patientCode(patient)}` : status === "disabled" ? "停用" : "可用"}${alert ? "・求助" : ""}</small></div>`;
  }).join("");
}

function displayStage(task) {
  if (["suspended", "parking_cart", "resuming"].includes(task.status)) return taskStatus[task.status];
  if (task.kind === "triage") return task.status === "arrived" ? "檢傷中" : "已叫號・前往檢傷";
  if (task.kind === "transport") return (task.waiting_for_trolley ? "等待推床" :
    transportPhase[floor.transportStage(task.nurse) || task.phase]) || taskStatus[task.status];
  return task.status === "en_route" && floor.stage(task.nurse) === "at_door"
    ? "等待醫護確認抵達" : taskStatus[task.status];
}

function taskLink(code) {
  return `<button type="button" class="case-link" data-select-case="${escapeHtml(code)}">${escapeHtml(code)}</button>`;
}

function taskCard(task, { grouped = false, emergency = false } = {}) {
  const source = sourceNames[task.source];
  const previous = task.suspended_nurse ? "・原 " + taskLink(`N${String(task.suspended_nurse).padStart(2, "0")}`) : "";
  const owner = task.nurse ? taskLink(task.nurse) : `尚未分配${previous}`;
  const park = task.park_destination ? `・${locationName(task.park_destination)}` : "";
  const destination = task.destination ? ` → ${task.destination}` : "";
  const wait = taskWait[task.wait_reason];
  return `<article data-task="${task.id}" data-priority="${task.priority}" class="nursing-task">
    <div class="task-title"><h4>#${task.id} · P${task.priority} · ${kindName[task.kind]}</h4><small>${source}${task.manual ? "・人工接管" : ""}</small></div>
    <p>${!grouped && task.patient ? taskLink(task.patient) + "・" : ""}${locationName(task.location)}${destination} · ${owner}
      ${task.trolley ? ` · ${task.trolley}` : ""}${park}</p>
    <div class="task-stage">${pill(displayStage(task), emergency ? "alert" : "warn")}
      ${task.timed_out ? pill("接單逾時", "alert") : ""}
      <span>${task.reassignments ? `改派 ${task.reassignments} 次 · ` : ""}等待 ${formatDuration(Math.floor(task.wait_ms / 1000))}</span></div>
    ${wait ? `<p>${wait}</p>` : ""}
    ${task.preempted_task ? `<p>中斷原任務 #${task.preempted_task}</p>` : ""}
    ${task.interrupted_by ? `<p>中斷本任務的評估 #${task.interrupted_by}</p>` : ""}
  </article>`;
}

function emergencyCase(patient, reason, tasks) {
  const waiting = reason ? `等待 ${formatDuration(Math.floor(reason.wait_ms / 1000))}` : "";
  return `<div class="emergency-case" data-emergency-patient="${patient.id}">
    <h4>${taskLink(patient.code)} <small>ID ${patient.id} · ${patient.level ? `Level ${patient.level}` : "待檢傷"}</small></h4>
    <p>${locationName(patient.location)} · ${patientStatus[patient.status]}
      ${patient.trolley ? " · " + patient.trolley : ""}${waiting ? " · " + waiting : ""}</p>
    ${reason?.er_full ? '<p class="critical-wait">急救床已滿</p>' : ""}
    ${reason?.wait_reason && reason.wait_reason !== "er_full" ? `<p>${taskWait[reason.wait_reason]}</p>` : ""}
    ${tasks.length ? tasks.map(task => taskCard(task, { grouped: true, emergency: true })).join("") :
      '<p>尚未分配護理師・等待派工</p>'}
  </div>`;
}

const clinicStages = {
  available: ["可診療", ""],
  standby: ["待命", ""],
  heading_to_room: ["等候病患", "已叫號・前往診間"],
  at_room: ["等候開始診療", "已叫號・已抵達"],
  consulting: ["診療中", "診療中"],
  wait_bed: ["等候轉運", "等待病床"],
  bed_reserved: ["等候轉運", "等待病床・已預留"],
  heading_to_er: ["前往支援", ""],
  returning_to_support: ["返回待命區", ""],
  disabled: ["停用", ""], er_reserved: ["已預留", "急救床已預留"],
  moving_er: ["等候交接", "轉送急救室"], er_arrived: ["等候護理支援", "已抵達"],
  resuscitating: ["急救中", "急救中"], wait_er: ["現場支援", "等待急救床"],
  or_reserved: ["已預留", "手術室已預留"], moving_or: ["等候交接", "轉送手術室"],
  or_arrived: ["等候護理支援", "已抵達"], surgery: ["手術中", "手術中"],
  wait_or: ["等候轉運", "等候手術"], wait_recovery: ["等候轉運", "等待術後留觀"],
  room_reserved: ["已預留", "診間已預留"], moving_room: ["等候交接", "轉送診間"],
  call_paused: ["暫停叫號", "複診任務進行中"],
};
const clinicHolds = {
  aid: "緊急評估・暫緩叫號", stretcher_wait: "臥床候診準備中", waiting_round: "候診巡視中", demo: "展示流程・暫緩叫號", transfer: "等待原轉送安全結束",
};
const erTransfer = {
  waiting_for_er: "等待急救床", waiting_for_dispatch: "等待轉送安排",
  queued: "等待現場支援", assigned: "現場支援待接單", en_route: "護理師前往現場", arrived: "現場支援中",
};
const orResource = { occupied: "OR01 使用中", available: "OR01 可用", waiting_for_staff: "等待護理支援" };

function formatDuration(seconds) {
  if (seconds === null) return "—";
  const minutes = String(Math.floor(seconds / 60)).padStart(2, "0");
  const remainder = String(seconds % 60).padStart(2, "0");
  return `${minutes}:${remainder}`;
}

function clinicMarkup(schedule) {
  const connection = $("#clinic-connection");
  if (!schedule) {
    connection.textContent = "核心尚未提供診間排程";
    connection.classList.add("warn");
    $("#clinic-rooms").replaceChildren();
    renderQueue("#clinic-queue", [], 7, null, "等待診間排程資料");
    renderQueue("#er-queue", [], 6, null, "等待急救排程資料");
    renderQueue("#or-queue", [], 5, null, "等待手術排程資料");
    $("#er-shortage").hidden = true;
    return;
  }
  const { rooms, queues, er_shortage: shortage } = schedule;
  connection.textContent = `一般 ${queues.general.length}・急救 ${queues.er.length}・手術 ${queues.or.length}`;
  connection.classList.remove("warn");
  $("#er-shortage").hidden = !shortage;
  $("#clinic-rooms").innerHTML = rooms.map(room => {
    const [doctor] = clinicStages[room.doctor_stage] || ["等候轉運"];
    const [, stage] = clinicStages[room.stage] || ["", patientStatus[room.stage] || "" ];
    const tone = room.stage === "consulting" ? "" : room.patient ? "warn" : "";
    return `<article class="clinic-room" data-clinic-room="${room.location}">
      <header class="clinic-room-heading">
        <h3><strong>${room.location}</strong> ${locationName(room.location)}</h3>
        <div class="clinic-doctor"><span>${room.doctor}</span> ${pill(doctor, tone)}</div>
      </header>
      <div class="clinic-patient">
        <div><small>${room.patient ? "正式分配" : "目前病患"}</small><strong>${room.patient ? escapeHtml(room.patient) : "—"}</strong></div>
        ${stage && stage !== doctor ? `<span class="clinic-stage">${stage}</span>` : ""}
      </div>
      <dl class="clinic-room-details">
        <div><dt>診療時間</dt><dd>${formatDuration(room.consultation_seconds)}</dd></div>
        <div><dt>預計候診</dt><dd>${room.waiting_count} 人</dd></div>
        <div><dt>使用率</dt><dd>${(room.utilization * 100).toFixed(1)}%</dd></div>
        <div><dt>預計下一位</dt><dd>${escapeHtml(room.next_patient || "—")}</dd></div>
      </dl>
    </article>`;
  }).join("");
  const projected = entry => entry.projected_room ? pill(entry.projected_room, "warn") : "—";
  renderQueue("#clinic-queue", queues.general, 7, entry => `
      <td class="${entry.level <= 2 ? "clinic-priority" : ""}">第 ${entry.level} 級</td>
      <td>${entry.effective_priority}</td><td>${entry.aging_boost ? `↑ ${entry.aging_boost} 級` : "—"}</td>
      <td>${formatDuration(entry.wait_seconds)}</td>
      <td>${entry.hold ? `<span class="muted">${escapeHtml(clinicHolds[entry.hold])}</span>` :
        projected(entry)}</td>`, "目前沒有一般候診病患");
  renderQueue("#er-queue", queues.er, 6, entry => `
      <td class="clinic-priority">第 ${entry.level} 級</td><td>${formatDuration(entry.wait_seconds)}</td>
      <td>${entry.hold ? clinicHolds[entry.hold] : erTransfer[entry.transport_state] || "等待轉送安排"}</td>
      <td>${projected(entry)}</td>`, "目前沒有等待急救的病患");
  renderQueue("#or-queue", queues.or, 5, entry => `
      <td>${surgeryUrgency[entry.surgery_urgency]}</td><td>${formatDuration(entry.wait_seconds)}</td>
      <td>${entry.hold ? clinicHolds[entry.hold] : orResource[entry.resource_state]}</td>`, "目前沒有等待手術的病患");
}

function renderQueue(selector, queue, columns, details, empty) {
  $(selector).innerHTML = queue.map(entry => `<tr data-clinic-patient="${escapeHtml(entry.patient)}">
    <td>${entry.rank}</td><th scope="row">${escapeHtml(entry.patient)}</th>${details(entry)}</tr>`).join("") ||
    `<tr><td colspan="${columns}" class="clinic-empty">${empty}</td></tr>`;
}

function scheduleMarkup(state) {
  const tasks = [...state.tasks].sort((a, b) => a.priority - b.priority || a.id - b.id);
  const patients = new Map(state.patients.map(patient => [patient.id, patient]));
  const critical = new Map(state.critical_cases.map(entry => [entry.patient_id, entry]));
  const groups = new Map();
  const emergency = [];
  const routine = [];
  for (const task of tasks) {
    if (task.priority > 1 && !(task.handoff && critical.has(task.patient_id))) {
      routine.push(taskCard(task));
    } else if (patients.has(task.patient_id)) {
      if (!groups.has(task.patient_id)) groups.set(task.patient_id, []);
      groups.get(task.patient_id).push(task);
    } else emergency.push(taskCard(task, { emergency: true }));
  }
  const cards = [];
  for (const [id, reason] of critical) cards.push(emergencyCase(patients.get(id), reason, groups.get(id) ?? []));
  for (const [id, related] of groups) {
    if (!critical.has(id)) cards.push(emergencyCase(patients.get(id), null, related));
  }
  function group(id, name, items, empty) {
    return `<section id="${id}" class="task-group"><h3>${name}<span aria-label="待處理數">${items.length}</span></h3>
      ${items.join("") || `<p class="muted">${empty}</p>`}</section>`;
  }
  const busy = state.staff.filter(member => member.kind === "nurse" &&
    member.status !== "available" && member.status !== "disabled").length;
  $("#task-count").textContent = state.tasks.length;
  $("#nursing-load").textContent = `護理師忙碌 ${busy}／${state.capacity.nurses}`;
  $("#tasks").innerHTML = group("emergency-tasks", "緊急事項 Emergency Tasks", [...cards, ...emergency], "目前沒有緊急事項") +
    group("routine-tasks", "一般事項 Routine Tasks", routine, "目前沒有一般事項");

  $("#events").innerHTML = state.events.map(event => {
    const time = new Date(event.time * 1000).toLocaleTimeString("zh-TW", { hour12: false });
    return `<li><time>${time}</time>${eventNames[event.kind] ?
      `<span class="event-kind ${["timeout", "preempt", "gpio", "ambulance"].includes(event.kind) ? "priority" : ""}">${eventNames[event.kind]}</span>` : ""
    }<span>${escapeHtml(event.message)}</span></li>`;
  }).join("") || '<li class="muted">目前沒有事件</li>';
}

const rescueTimeline = {
  reported: "收到求助", queued: "建立任務", preempted: "搶占", arrived: "護理師抵達", assessed: "完成評估",
  er_reserved: "預留急救床", er_transfer: "轉送 ER", resuscitating: "急救",
  or_reserved: "預留手術室", or_transfer: "轉送 OR", surgery: "手術", observation: "留觀", done: "完成",
};
const personNo = (prefix, value) => value ? `${prefix}${String(value).padStart(2, "0")}` : "—";

function renderOperations(state) {
  const { emergencies, triage_stations: triage, observation_queue: observation } = state;
  const warnings = emergencies.filter(event => event.resource_wait && event.stage !== "done").length;
  $("#emergency-tally").textContent = warnings ? `${warnings} 件等待資源` : `${emergencies.length} 件事件`;
  $("#emergency-tally").classList.toggle("alert", warnings > 0);
  $("#emergency-reports").innerHTML = [...emergencies].sort((a, b) =>
    Number(a.stage === "done") - Number(b.stage === "done") || b.id - a.id).slice(0, 20).map(event => {
    const stage = patientStatus[event.stage] || taskStatus[event.stage] || event.stage;
    const timeline = Object.entries(event.timeline).sort((a, b) => a[1] - b[1]);
    return `<article class="operation-card ${event.stage === "done" ? "" : "live"}" data-emergency="${event.id}">
      <div class="task-title"><h3>事件 #${event.id}・${escapeHtml(event.patient || "待辨識")}</h3>
        ${pill(stage, event.stage === "done" ? "" : "alert")}</div>
      <p>${sourceNames[event.source]}・${locationName(event.location)}・第 ${event.level || "—"} 級・優先權 ${event.priority}</p>
      <p>等待 ${event.wait_seconds} 秒・回應 ${event.timeline.arrived == null ? "—" : `${(event.timeline.arrived / 1000).toFixed(1)} 秒`}
        ・${personNo("N", event.nurse)}・${personNo("T", event.trolley)}・${locationName(event.destination)}
        ${event.preempted_task ? `・搶占 #${event.preempted_task}` : ""}</p>
      <ol class="rescue-timeline">${timeline.map(([step, time]) =>
        `<li>${rescueTimeline[step]} <time>+${(time / 1000).toFixed(1)} 秒</time></li>`).join("")}</ol>
    </article>`;
  }).join("") || '<p class="muted">目前沒有緊急事件。</p>';
  const bay = state.patients.filter(p => p.ambulance && p.location === "AMB");
  const reception = bay.map(p => {
    const task = state.tasks.find(t => t.patient_id === p.id && t.kind === "transport");
    const status = p.status === "triaging" ? "入口檢傷" :
      task?.wait_reason ? taskWait[task.wait_reason] :
      p.waiting_for_stretcher ? stretcherWait[p.waiting_for_stretcher] : patientStatus[p.status];
    return `${p.code} ${status}${task?.trolley ? `・${task.trolley}` : ""}`;
  });
  $("#ancillary-schedule").innerHTML = triage.map(station =>
    `<article class="operation-card"><h3>${station.location}・${station.status === "disabled" ? "停用" :
      station.patient ? taskStatus[station.status] : "可用"}</h3><p>${personNo("N", station.nurse)}・${station.patient || "—"}
      ・已執行 ${station.elapsed_seconds} 秒・使用率 ${(station.utilization * 100).toFixed(1)}%
      ・共用候診 ${station.waiting_count} 人・下一位 ${station.next_patient || "—"}</p></article>`).join("") +
    `<article class="operation-card"><h3>留觀候床 ${observation.length} 人</h3>
      <p>${observation.map((entry, i) => `${i + 1}. ${entry.patient} ${patientStatus[entry.status]}`).join("・") || "目前沒有候床病患"}</p></article>` +
    (bay.length ? `<article class="operation-card" id="ambulance-reception"><h3>救護車入口 ${bay.length} 人</h3>
      <p>${escapeHtml(reception.join("｜"))}</p></article>` : "");
  $("#suspended-tasks").innerHTML = state.tasks.filter(task =>
    ["suspended", "parking_cart", "resuming"].includes(task.status)).map(task =>
    `<article class="operation-card"><h3>#${task.id}・${kindName[task.kind]}・${taskStatus[task.status]}</h3>
      <p>${task.patient || "—"}・原指派 ${personNo("N", task.suspended_nurse)}
      ・緊急任務 #${task.interrupted_by || "—"}・已等待 ${Math.floor((state.clock_ms - task.suspended_at) / 1000)} 秒</p>
      <p>中斷階段 ${taskStatus[task.suspended_from]}・原推床 ${personNo("T", task.suspended_trolley)}・剩餘 ${Math.ceil(task.remaining_ms / 1000)} 秒</p></article>`).join("") ||
    '<p class="muted">目前沒有暫停的任務。</p>';
}

function renderObservation(state) {
  const patients = new Map(state.patients.map(p => [p.id, p]));
  const compactTime = ms => formatDuration(Math.max(0, Math.floor(ms / 1000)));
  const waiting = state.patients.filter(p => p.follow_up);
  const rounds = state.tasks.filter(task => task.kind === "round");
  $("#observation-summary").textContent = `巡房 ${rounds.length}・等待或進行複診 ${waiting.length}`;
  $("#observation-beds").innerHTML = state.beds.map(bed => {
    const p = patients.get(bed.patient_id);
    if (bed.status !== "occupied" || !p)
      return `<tr><th scope="row">${bed.location}</th><td colspan="6">${({ available: "可用", reserved: "已預留", disabled: "停用" })[bed.status]}</td></tr>`;
    const stay = p.observation;
    const active = rounds.find(task => task.patient_id === p.id);
    const notes = (p.observation_events ?? []).map(entry => `<small>${careEvent[entry.event] || entry.event}
      ${entry.actor ? " · " + entry.actor : ""} · ${compactTime(entry.ago_ms)} 前</small>`).join("");
    return `<tr data-observation-bed="${bed.location}"><th scope="row">${bed.location}</th>
      <td>${taskLink(p.code)}<small>第 ${p.level} 級</small></td>
      <td>${stay.postoperative ? "術後留觀" : "一般留觀"}<small>${conditionStatus[p.condition_status]}</small></td>
      <td>${p.primary_doctor_id || "—"}<small>護理 ${p.assigned_nurse_id || "—"}</small></td>
      <td>${compactTime(stay.elapsed_ms)}</td><td>下次 ${compactTime(stay.next_round_in_ms)}
        ${stay.overdue ? pill("逾時", "alert") : ""}
        <small>${stay.last_round_at_ms ? `上次 ${compactTime(stay.last_round_ago_ms)} 前` : "尚未巡房"}</small>
        <small>${active ? `#${active.id} · ${taskStatus[active.status]} · ${active.nurse || "尚未分配"}` : "等待排程時間"}</small></td>
      <td>${p.emergency_state || p.condition_status === "critical" ? pill("緊急事件", "alert") :
        p.follow_up ? doctorDuty[p.follow_up.stage] || "等待複診" : "—"}${notes}</td></tr>`;
  }).join("");
  $("#observation-staff").innerHTML = [
    `<article class="operation-card"><h3>巡房派工</h3><p>${rounds.map(task => `${task.nurse || "待派工"} → ${task.location}`).join("・") || "目前沒有巡房任務"}</p></article>`,
    `<article class="operation-card"><h3>複診任務</h3><p>${waiting.map(p => `${p.code}・${p.follow_up.doctor || "等待醫師"}`).join("・") || "目前沒有複診任務"}</p></article>`,
    `<article class="operation-card"><h3>醫師工作與位置</h3><p>${state.staff.filter(staff => staff.kind !== "nurse").map(staff =>
      `${staff.id}・${staff.status === "disabled" ? "停用" : doctorDuty[staff.duty] || patientStatus[staff.duty] || "待命"}・${locationName(staff.location)}
      ${staff.suspended_patient_id ? "（原診療暫停）" : ""}`).join("<br>")}</p></article>`,
  ].join("");
}

const usageLabels = ["護理師", "醫師", "急救床", "手術室", "留觀病床", "移動推床"];

function performanceRows(state) {
  const stats = state.statistics;
  const perf = state.performance;
  const care = state.care_statistics;
  const seconds = ms => `${(ms / 1000).toFixed(1)} 秒`;
  const average = (sum, count) => count ? seconds(sum / count) : "—";
  return [
    ["系統生成", state.attendance.system_generated], ["手機掛號", state.attendance.phone_registered],
    ["完成診療人數", perf.visits_done], ["完成病患數", stats.completed],
    ["一般候診平均時間", average(stats.wait_ms, stats.wait_count)], ["一般候診最長時間", seconds(perf.max_wait_ms)],
    ...perf.levels.map((level, i) => [`第 ${i + 1} 級平均候診`, average(level.wait_ms, level.count)]),
    ["緊急求助平均回應", average(stats.response_ms, stats.response_count)], ["最大回應時間", seconds(perf.max_response_ms)],
    ["急救床預留至接人", average(perf.transfer_wait_ms, perf.transfer_count)],
    ["巡房完成", care.rounds], ["巡房逾時", care.overdue],
    ["平均巡房延遲", average(care.round_delay_ms, care.round_starts)],
    ["醫師複診完成", care.reviews], ["平均複診反應", average(care.review_response_ms, care.review_arrivals)],
    ["醫師任務暫停", care.interruptions], ["醫師任務恢復", care.resumes],
    ["暫停叫號累計", seconds(care.paused_room_ms)], ["留觀再急救", care.repeat_er],
    ["一般留觀平均時間", average(care.observation_ms, care.observation_count)],
    ["術後留觀平均時間", average(care.postoperative_ms, care.postoperative_count)],
    ["急救資源平均等待", average(care.er_wait_ms, care.er_wait_count)],
    ["手術資源平均等待", average(care.or_wait_ms, care.or_wait_count)],
    ["搶占次數", stats.preempted], ["暫停任務數", state.tasks.filter(task => task.status === "suspended").length],
    ["恢復任務數", perf.resumed], ["逾時改派次數", stats.reassigned],
    ["真實經過時間", seconds(perf.elapsed_ms)], ["模擬經過時間", seconds(state.simulation.clock_ms)],
    ["出院吞吐量", perf.elapsed_ms > 0 ? `${(stats.completed * 60000 / perf.elapsed_ms).toFixed(2)} 人／實際分鐘` : "—"],
  ];
}

function flowRows(state) {
  const countPatients = test => state.patients.filter(test).length;
  const carts = state.trolleys;
  const countCarts = test => carts.filter(test).length;
  return [
    ["等待檢傷", countPatients(p => p.status === "triage")],
    ["一般坐姿候診", countPatients(p => p.status === "waiting" && p.posture === "sitting")],
    ["臥床候診", state.waiting_bays.filter(b => ["occupied", "emergency"].includes(b.status)).length],
    ["等待推床／臥床位", countPatients(p => p.waiting_for_stretcher)],
    ["等待急救", state.clinic_schedule.queues.er.length],
    ["空閒推床", countCarts(t => t.status === "available")],
    ["病患占用推床", countCarts(t => t.status.startsWith("occupied_") || t.status === "transporting" ||
      t.patient_id && state.patients.some(p => p.id === t.patient_id && p.trolley === t.id))],
    ["轉送及歸還推床", countCarts(t => ["fetching", "to_patient", "transporting", "returning"].includes(t.status))],
  ];
}

function monitoring(state) {
  const urgent = state.tasks.filter(task => urgentKind(task.kind));
  const freeBeds = state.beds.filter(b => b.status === "available").length;
  const busyRooms = state.rooms.filter(room => room.patient_id).length;
  $("#metrics").innerHTML = [
    ...flowRows(state), ["使用中診間", `${busyRooms} / ${state.capacity.doctors}`],
    ["系統產生病患", state.attendance.system_generated], ["手機掛號病患", state.attendance.phone_registered],
    ["進行中求助", urgent.length], ["可用床位", `${freeBeds} / ${state.capacity.beds}`],
  ].map(([label, count]) => `<div class="metric">${label}<strong>${count}</strong></div>`).join("");
  $("#walk-speed").textContent = `步行動畫 ${state.walk_ms / 1000} 秒`;
  $("#resources").innerHTML = state.performance.utilization.map((ratio, index) => `<div class="resource">
     <span>${usageLabels[index]}</span><meter aria-label="${usageLabels[index]}使用率" min="0" max="1" value="${ratio}"></meter>
     <strong>${(ratio * 100).toFixed(1)}%</strong></div>`).join("");
  $("#statistics").innerHTML = performanceRows(state).map(([label, count]) =>
    `<div><dt>${label}</dt><dd>${count}</dd></div>`).join("");
  $("#export-metrics").disabled = false;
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

if (devMode) {
  $("#simulation").open = true;
  for (const element of $$("[data-legacy]")) element.hidden = false;
} else {
  controls.elements.initial.disabled = true;
  controls.elements.speed.disabled = true;
}

function updateSimulation(state) {
  $("#simulation").hidden = !state.demo;
  $("#simulation-link").hidden = !state.demo;
  login.hidden = state.authenticated;
  controls.hidden = !state.authenticated;
  resourcesForm.hidden = !state.authenticated;
  emergencyForm.hidden = !state.authenticated || !devMode;
  $("#care-tools").hidden = !state.authenticated;
  if (state.care_settings) {
    const key = JSON.stringify(state.care_settings);
    if (key !== careSettingsKey) {
      careSettingsKey = key;
      for (const [name, value] of Object.entries(state.care_settings)) careSettings.elements[name].value = value;
    }
    const candidates = state.patients.filter(p => ["bed", "recovery"].includes(p.status));
    const candidateKey = candidates.map(p => p.id).join(",");
    if (candidateKey !== careChoicesKey) {
      careChoicesKey = candidateKey;
      const select = careScenario.elements.patient;
      const selected = select.value;
      select.innerHTML = '<option value="0">請選擇病患</option>' + candidates.map(p =>
        `<option value="${p.id}">${p.code}｜${p.location}</option>`).join("");
      if (candidates.some(p => String(p.id) === selected)) select.value = selected;
    }
  }
  if (state.capacity) {
    const key = JSON.stringify(state.capacity);
    if (key !== capacityKey) {
      capacityKey = key;
      for (const [name, value] of Object.entries(state.capacity)) resourcesForm.elements[name].value = value;
    }
    const choices = state.patients.filter(p => p.status !== "discharged").map(p => [p.id, p.code]);
    const keyChoices = JSON.stringify(choices);
    if (keyChoices !== emergencyChoices) {
      emergencyChoices = keyChoices;
      const select = emergencyForm.elements.patient;
      const old = select.value;
      select.innerHTML = choices.map(([id, code]) => `<option value="${id}">${escapeHtml(code)}</option>`).join("");
      if (choices.some(([id]) => String(id) === old)) select.value = old;
    }
    emergencyForm.querySelector("button").disabled = !choices.length;
  }
  const sim = state.simulation;
  $("#simulation-status").textContent = !state.online ? "C Core 離線" : !sim.configured ? "尚未建立" :
    `${sim.running ? "執行中" : "已暫停"} · ${sim.spawned} 位到院`;
  if (sim) {
    if (lastArrivalSetting !== sim.auto_arrivals) {
      lastArrivalSetting = sim.auto_arrivals;
      controls.elements.auto_arrivals.value = String(sim.auto_arrivals !== false);
    }
    const key = `${sim.seed}:${sim.initial}:${sim.interval}:${sim.speed}`;
    if (key !== configKey) {
      configKey = key;
      for (const name of ["seed", "interval", "speed"])
        controls.elements[name].value = sim[name];
      controls.elements.initial.value = Math.max(5, sim.initial);
    }
    if (agingInterval !== sim.aging_interval) {
      agingInterval = sim.aging_interval;
      controls.elements.aging_interval.value = agingInterval;
      $("#aging-summary").textContent = `每 ${agingInterval} 個模擬秒提升一級，第 4、5 級最多提升至 Priority 3。`;
    }
  }
  for (const button of $$("button", controls)) {
    const needsScene = button.name === "event" || ["pause", "configure", "arrivals"].includes(button.value);
    button.disabled = pending || !state.online || (needsScene && !sim?.configured) ||
      (state.presentation?.stage && ["reset", "routine", "congestion"].includes(button.value)) ||
      (button.value === "start" && Boolean(sim?.running)) || (button.value === "pause" && !sim?.running);
  }
}

function render(state) {
  if (state.online && !devMode && state.presentation?.stage === 0 && !state.simulation.configured && state.controller?.visible !== undefined) {
    const { enabled, gpio, last_key } = state.controller;
    state = { ...state, controller: { enabled, gpio, last_key },
      events: state.events.filter(event => event.kind !== "reaper") };
    for (const key of ["tasks", "history", "emergencies"])
      state[key] = state[key].map(item => item.source === "reaper" ? { ...item, source: "controller" } : item);
  }
  lastState = state;
  const led = $("#congestion-led");
  const congestion = state.congestion;
  led.dataset.state = congestion?.state ?? "";
  const label = { GREEN: "NORMAL", YELLOW: "BUSY", RED: "OVERLOAD" };
  const ledText = congestion ? `${congestion.state} · ${label[congestion.state]} · 候診 ${congestion.queue}${
    congestion.critical_waiting ? ` · ${congestion.critical_waiting} 人等待急救床` : ""}` : "擁塞狀態離線";
  if (led.textContent !== ledText) led.textContent = ledText;
  controller.update(state);
  renderResourceLoad(state);
  updateSimulation(state);
  if (!state.online) {
    $("#metrics").setAttribute("aria-label", "上次同步的急診概況");
    const clinic = $("#clinic-connection");
    clinic.textContent = "離線・等待重新同步";
    clinic.classList.add("warn");
    floor.update(state);
    caseView.update(state);
    presentation.update(state);
    views(state);
    return;
  }
  $("#metrics").setAttribute("aria-label", "急診概況");
  floor.update(state);
  const byId = new Map(state.patients.map(p => [p.id, p]));
  const urgent = state.tasks.filter(task => urgentKind(task.kind));
  roomMarkup(state, byId, location => urgent.filter(task => task.location === location));
  monitoring(state);
  renderOperations(state);
  renderObservation(state);
  clinicMarkup(state.clinic_schedule);
  scheduleMarkup(state);
  renderTimeline(state);
  caseView.update(state);
  presentation.update(state);
  views(state);
  calls(state, state.patients);
}

const feed = stream("dashboard", render, undefined, transport => {
  controller.setConnected(transport === "online");
  const labels = { connecting: "WebSocket 連線中", online: "WebSocket 已連線", offline: "WebSocket 重連中" };
  $("#transport").textContent = labels[transport];
  $("#live-link").textContent = labels[transport];
  $("#transport").classList.toggle("warn", transport !== "online");
}, devMode);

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
  if (action === "configure" && !devMode) data.speed = lastState.simulation.speed;
  if (action === "congestion") {
    data.initial = data.h_initial;
    data.interval = data.h_interval;
  }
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

resourcesForm.addEventListener("submit", async event => {
  event.preventDefault();
  try {
    const values = Object.fromEntries(new FormData(resourcesForm));
    await request("/api/demo/resources", values);
    await feed.refresh();
    notice("資源已更新。");
  } catch (error) { notice(error.message, true); }
});

for (const [form, endpoint, success] of [
  [careSettings, "/api/demo/care/settings", "留觀參數已套用。"],
  [careScenario, "/api/demo/care/scenario", "留觀情境已觸發。"],
]) form.addEventListener("submit", async event => {
  event.preventDefault();
  try {
    await request(endpoint, Object.fromEntries(new FormData(form)));
    await feed.refresh();
    notice(success);
  } catch (error) { notice(error.message, true); }
});

emergencyForm.addEventListener("submit", async event => {
  event.preventDefault();
  const patient = new FormData(emergencyForm).get("patient");
  if (!patient) return;
  try {
    await request(`/api/demo/emergency/${encodeURIComponent(patient)}`, {});
    await feed.refresh();
    notice("已送出緊急求助。");
  } catch (error) { notice(error.message, true); }
});

$("#export-metrics").addEventListener("click", () => {
  if (!lastState?.online) return;
  const rows = [["指標", "數值"], ["Seed", lastState.simulation.seed], ["模擬速度", lastState.simulation.speed],
    ["到院間隔（模擬秒）", lastState.simulation.interval], ...Object.entries(lastState.capacity),
    ...flowRows(lastState), ...performanceRows(lastState), ...lastState.performance.utilization.map((ratio, i) =>
      [`${usageLabels[i]}使用率`, (ratio * 100).toFixed(1) + "%"])];
  const csv = rows.map(row => row.map(value => '"' + String(value).replaceAll('"', '""') + '"').join(",")).join("\r\n");
  const url = URL.createObjectURL(new Blob(["﻿", csv], { type: "text/csv;charset=utf-8" }));
  const anchor = document.createElement("a");
  anchor.href = url;
  anchor.download = "er-command-performance.csv";
  anchor.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
});

feed.start();
