import { personal } from "./mobile.js";
import { $, $$, escapeHtml, kindName, locationName, notice, patientStatus, pill, request, roleName, stream,
  conditionStatus, doctorDuty, careEvent, surgeryUrgency, taskStatus, transportPhase, urgentKind } from "./shared.js";

const identity = $("#identity");
const content = $("#content");
let role = sessionStorage.getItem("er-role") || "N03";
let lastMarkup = "";
let currentRole = "";
let busy = false;

function levelField(optional = false, existing = 0) {
  return `<label>模擬檢傷級別<select name="level">${optional ? '<option value="0">保留原級別</option>' : ""}
    ${[1, 2, 3, 4, 5].map(i => `<option value="${i}" ${(existing || (optional ? 0 : 3)) === i ? "selected" : ""}>第 ${i} 級</option>`).join("")}
  </select></label>`;
}

const bedField = (checked = false) =>
  `<label class="check"><input type="checkbox" name="needs_bed" ${checked ? "checked" : ""}>看診後可能需要留觀床</label>`;

const stretcherField = checked =>
  `<label class="check"><input type="checkbox" name="needs_stretcher" ${checked ? "checked" : ""}>需要臥床候診</label>`;

const rescueField = '<label class="check"><input type="checkbox" name="needs_er">第 2 級需急救</label>';

function taskCard(task, state) {
  const patient = state.cases.find(p => p.id === task.patient_id);
  const heading = [task.patient, locationName(task.location), kindName[task.kind]].filter(Boolean).join("｜");
  const form = (action, inner) =>
    `<form class="stack" data-action="task" data-id="${task.id}" data-lease="${task.lease}" data-instance="${state.instance}" data-step="${action}">${inner}</form>`;
  let next;
  if (task.handoff && task.status === "arrived") {
    next = '<p class="muted">現場急救支援中。請留在病患旁，直到轉送護理師抵達並完成照護交接。</p>';
  } else if (["parking_cart", "resuming"].includes(task.status)) {
    next = `<p class="muted">${taskStatus[task.status]}</p>`;
  } else if (task.kind === "triage") {
    next = task.status === "arrived" ?
      form("complete", `${levelField(false, patient?.level)}${bedField(patient?.needs_bed)}${stretcherField(patient?.needs_stretcher)}${rescueField}<button>完成檢傷</button>`) :
      '<p class="muted">雙方抵達檢傷站後即可開始評估。</p>';
  } else if (task.kind === "transport") {
    next = {
      assigned: () => form("accept", "<button>接單並前往</button>"),
      en_route: () => task.return_only ? '<p class="muted">前往回收空推床。</p>' :
        !task.pickup_ready ? '<p class="muted">等候抵達接人點及完成交接。</p>' :
          form("pickup", task.reception ? "<button>確認救護車交接</button>" : "<button>已接到病患</button>"),
      arrived: () => task.reception ? form("complete", `${levelField(false, patient?.level)}${bedField(patient?.needs_bed)}${rescueField}<button>完成入口檢傷</button>`) :
        '<p class="muted">等待交接。</p>',
      picked_up: () => !task.delivery_ready ? '<p class="muted">轉送中。</p>' :
        form("deliver", "<button>確認送達</button>"),
      returning: () => '<p class="muted">病患已交接。空床歸還後，您可承接下一項任務。</p>',
    }[task.status]();
  } else if (task.kind === "waiting_round" && task.status === "arrived") {
    next = form("complete", '<label>巡視評估<select name="assessment"><option value="stable">穩定</option><option value="critical">需要急救</option></select></label><button>完成候診巡視</button>');
  } else if (task.kind === "support" && task.status === "arrived") {
    next = task.waiting_support ? form("complete", "<button>完成現場支援</button>") :
      '<p class="muted">已就緒，由醫師開始及完成處置。</p>';
  } else if (task.kind === "round" && task.status === "assigned") next = form("accept", "<button>接單並前往巡房</button>");
  else if (task.kind === "round" && task.status === "en_route")
    next = form("arrive", `<button ${task.arrival_ready ? "" : "disabled"}>抵達病床並開始巡房</button>`);
  else if (task.status === "assigned") next = form("accept", "<button>接單並出發</button>");
  else if (task.status === "en_route") next = form("arrive", `<button ${task.arrival_ready ? "" : "disabled"}>已抵達</button>`);
  else if (task.kind === "site" && !task.patient) {
    next = form("link", state.nearby.length ?
      `<label>現場病患<select name="patient" required><option value="">請選擇病患</option>
        ${state.nearby.map(p => `<option value="${p.id}">${p.code}｜${patientStatus[p.status]}</option>`).join("")}
      </select></label><button>確認病患</button>` : '<p class="muted">現場目前沒有可關聯的掛號案件。</p>');
  } else if (patient?.observation?.active && ["round", "nursing_help", "aid", "site"].includes(task.kind)) {
    next = form("complete", `<label>病況評估<select name="assessment">
      ${Object.entries(conditionStatus).map(([key, label]) => `<option value="${key}">${label}</option>`).join("")}
      </select></label><button>${task.kind === "round" ? "完成巡房" : "完成評估"}</button>`);
  } else {
    next = form("complete", task.kind === "escort" ? "<button>完成帶位</button>" :
      `${levelField(true)}${bedField(patient?.needs_bed)}${rescueField}<button>完成評估</button>`);
  }
  return `<section class="panel stack ${urgentKind(task.kind) ? "aid" : ""}">
    <div class="case-heading"><h2>${heading}</h2>${pill(task.handoff && task.status === "arrived" ? "等待急救交接" :
      task.kind === "triage" ? task.status === "arrived" ? "檢傷中" : "已叫號・前往檢傷" : transportPhase[task.phase] || taskStatus[task.status], "warn")}</div>
    ${task.kind === "transport" ? `<dl class="case-details"><div><dt>接人地點</dt><dd>${locationName(task.location)}</dd></div>
      <div><dt>轉送目的地</dt><dd>${task.destination}</dd></div><div><dt>移動式推床</dt><dd>${task.trolley}</dd></div></dl>` : ""}
    ${task.auto_managed ? pill("自動執行") : task.manual ? pill("人工接管") : ""}
    ${task.auto_managed && !task.handoff && !["parking_cart", "resuming"].includes(task.status) ? form("takeover", '<button class="secondary">接管此任務</button>') : ""}
    ${patient ? `<p class="muted">症狀：${escapeHtml(patient.symptoms)}</p>` : ""}
    ${task.timed_out ? '<p class="muted">接單已逾時，可能改派。</p>' : ""}
    ${task.ack_seconds !== null ? `<p class="muted">通報至接單 ${task.ack_seconds} 秒${task.travel_seconds !== null ?
      `｜接單至抵達 ${task.travel_seconds} 秒` : ""}</p>` : ""}
    ${next}</section>`;
}

function triagePanel(state) {
  if (!state.can_triage) return "";
  return `<section class="panel"><h2>待檢傷名單</h2>${state.triage.length ? state.triage.map(p =>
    `<details class="subcard" data-case="${p.id}"><summary>${p.code}｜${locationName(p.location)}</summary>
      <p class="muted">症狀：${escapeHtml(p.symptoms)}</p>
      <form data-action="triage" data-id="${p.id}" data-instance="${state.instance}"><button>開始檢傷</button></form>
    </details>`).join("") : '<p class="muted">目前沒有待檢傷病患。</p>'}</section>`;
}

function roomPanel(state) {
  if (!state.room) return "";
  if (state.doctor && Object.hasOwn(doctorDuty, state.doctor.duty) && state.doctor.duty !== "idle")
    return `<section class="panel"><h2>${locationName(state.room.location)}</h2>
      <p>${doctorDuty[state.doctor.duty]}｜暫停叫號</p></section>`;
  const patient = state.cases.find(p => p.id === state.room.patient_id);
  if (!patient) return `<section class="panel"><h2>${locationName(state.room.location)}</h2>
    <p class="muted">${state.room.location.startsWith("ER") ? "等待急救支援指派。" :
      state.room.location === "OR01" ? "等待手術指派。" : "診間可用，等待叫號。"}</p></section>`;
  const procedure = state.room.location.startsWith("ER") ? "急救" :
    state.room.location === "OR01" ? "手術" : null;
  const canStart = ["called", "er_arrived", "or_arrived"].includes(patient.status);
  const active = ["consulting", "resuscitating", "surgery"].includes(patient.status);
  const canTakeover = patient.auto_managed && (canStart || active || (procedure &&
    ["er_reserved", "or_reserved", "moving_er", "moving_or"].includes(patient.status)));
  const waitingForStaff = procedure && !(state.room.doctor_ready && state.room.support_ready);
  const action = procedure ?? "看診";
  const outcomes = procedure === "手術" ? '<option value="bed">術後留觀</option>' :
    `<option value="leave">離院</option><option value="bed" ${patient.needs_bed ? "selected" : ""}>等待病床</option>
      ${procedure ? '<option value="resume">回一般診療</option><option value="surgery">需要手術</option>' : ""}`;
  const urgencyField = procedure === "急救" ? `<label data-surgery-urgency hidden>手術緊急程度
    <select name="surgery_urgency">${Object.entries(surgeryUrgency).map(([code, label]) =>
      `<option value="${code}" ${code === "2" ? "selected" : ""}>${label}</option>`).join("")}</select></label>` : "";
  return `<section class="panel stack"><div class="case-heading"><h2>${locationName(state.room.location)}｜${patient.code}</h2>
    ${pill(patientStatus[patient.status], "warn")}</div>
    <p class="muted">目前位置：${locationName(patient.location)}｜症狀：${escapeHtml(patient.symptoms)}</p>
    ${procedure && state.room.nurse ? `<p>支援護理師 ${state.room.nurse}</p>` : ""}
    ${canTakeover ? `<form data-action="visit" data-id="${patient.id}" data-step="takeover">
      <button class="secondary">接管診療</button></form>` : ""}
    ${canStart || active ? `<form class="stack" data-action="visit" data-id="${patient.id}" data-step="${canStart ? "start" : "finish"}">
      ${canStart ? `<button ${waitingForStaff ? "disabled" : ""}>開始${action}</button>` :
        `<label>${action}後安排<select name="outcome">${outcomes}</select></label>${urgencyField}<button>完成${action}</button>`}
    </form>` : ""}
    ${waitingForStaff && canStart ? '<p class="muted">等候醫師及支援護理師抵達後開始。</p>' : ""}
  </section>`;
}

function reviewPanel(state) {
  const job = state.doctor?.review;
  if (!job) return "";
  const form = (step, contents) => `<form class="stack" data-action="review" data-step="${step}" data-id="${job.patient_id}"
    data-lease="${job.lease}" data-review-id="${job.id}" data-instance="${state.instance}">${contents}</form>`;
  const patient = state.cases.find(p => p.id === job.patient_id);
  const options = `<label>複診後安排<select name="outcome"><option value="continue">繼續留觀</option>
    <option value="adjust">延長留觀</option><option value="rescue">啟動急救</option>
    ${patient?.primary_doctor_id === state.role ? '<option value="discharge">確認出院</option>' : ""}</select></label>`;
  const actions = {
    follow_up_pending: () => form("accept", "<button>接受複診</button>"),
    moving_to_bed: () => form("arrive", `<button ${job.ready ? "" : "disabled"}>抵達病床</button>`),
    follow_up_arrived: () => form("start", "<button>開始複診</button>"),
    follow_up: () => form("finish", `${options}<button>完成複診</button>`),
  };
  return `<section class="panel stack"><h2>複診｜${job.patient}・${locationName(job.location)}</h2>
    <p>${doctorDuty[job.stage]}</p>${actions[job.stage]?.() || ""}
    ${job.simulated ? form("takeover", '<button class="secondary">人工接管複診</button>') : ""}</section>`;
}

function primaryPanel(state) {
  if (!state.doctor) return "";
  return `<section class="panel stack"><h2>我的主責病患</h2>${state.primary_cases.map(p =>
    `<details class="subcard" data-case="care-${p.id}"><summary>${p.code}｜${p.observation.active ?
      p.observation.postoperative ? "術後留觀" : "一般留觀" : patientStatus[p.status] || "—"}
      ${p.follow_up ? "・等待複診" : ""}</summary>
      <p>${locationName(p.location)}｜${conditionStatus[p.condition_status]}</p>
      ${["bed", "recovery"].includes(p.status) && !p.follow_up && p.condition_status === "stable" &&
        !p.emergency_state && state.doctor.duty === "idle" ?
        `<form data-action="bed" data-id="${p.id}"><button class="secondary">確認出院</button></form>` : ""}
      <ul>${p.care_history.map(entry => `<li>${careEvent[entry.event]}・${entry.actor || "—"}・${locationName(entry.location)}</li>`).join("")}</ul>
    </details>`).join("") || '<p class="muted">目前沒有主責病患。</p>'}</section>`;
}

function showSurgeryUrgency(form) {
  const field = $("[data-surgery-urgency]", form);
  if (field) field.hidden = form.elements.outcome.value !== "surgery";
}

let current, connected = false;
const endpoint = "/api/staff/control";
function command(action, fields = {}) {
  return { role, action, instance: current.instance, version: current.member.control_version, ...fields };
}
function controls(state) {
  if (!state.member || !state.simulation?.configured) return "";
  const {mode, display_id, controlled} = state.member;
  if (state.doctor) return state.presenting ? "<p>Auto · 醫師觀察視角</p>" : "";
  const taken = controlled && !state.mine;
  return `<div class="stack" id="nurse-controls">
    <p>${pill(mode)} ${controlled ? escapeHtml(display_id || role) + (state.mine ? " · 由你操作" : " · 已被接管") : "中央排程與執行"}</p>
    ${taken ? "" : `<label>值勤暱稱<input id="player-name" maxlength="16" placeholder="${role}" value="${escapeHtml(display_id)}"></label>
    <div class="buttons">${["Auto", "Assisted", "Manual"].map(m =>
      `<button data-mode="${m}" aria-pressed="${mode === m}" class="${mode === m ? "" : "secondary"}" ${mode === m ? "disabled" : ""}>${m}</button>`).join("")}</div>
    <small>Assisted 接中央派單，Manual 自主領單。緊急調度優先，失聯 15 秒交回 Auto。</small>`}
  </div>`;
}

function work(task, state) {
  const {status, kind} = task;
  const clock = state.simulation.clock_ms;
  const seconds = Math.max(0, Math.ceil((task.due - clock) / 1000));
  const phase = transportPhase[task.phase] || taskStatus[status];
  let step = "";
  if (status === "assigned") step = "接單並出發";
  if (status === "en_route" && kind !== "triage" && !task.return_only)
    step = kind === "transport" ? "確認接人" : "確認抵達";
  if (status === "picked_up") step = "確認送達";
  if (status === "arrived" && !task.handoff && (kind !== "support" || task.waiting_support))
    step = task.reception ? "完成入口檢傷" : "完成評估與回報";
  const ready = state.simulation.running && (status === "assigned" || (!seconds &&
    (kind !== "transport" || status !== "en_route" || task.pickup_ready)));
  const timeout = Math.max(0, state.ack_timeout - Math.floor((clock - task.assigned_sim) / 1000));
  return `<section class="panel stack ${task.priority < 2 ? "aid" : ""}">
    <h2>#${task.id} · ${kindName[kind]} ${task.patient || ""}</h2>
    <p>${task.claimed ? "自主領單" : "中央派工"} · P${task.priority} · ${phase}</p>
    <p>${locationName(task.location)}${task.destination ? " → " + locationName(task.destination) : ""} ${task.trolley || ""}</p>
    ${status === "picked_up" ? "<strong>🔒 載人轉送中，不可搶占</strong>" : ""}
    ${task.handoff ? "<p>等待安全交接</p>" : ""}
    ${task.park_destination ? `<p>安全停放 → ${task.park_destination}</p>` : ""}
    ${task.preempted_task ? `<p>搶占原任務 #${task.preempted_task}</p>` : ""}
    ${state.mine && step ? `<button data-confirm="${task.id}" data-phase="${status}" data-lease="${task.lease}" ${ready ? "" : "disabled"}>
      ${step}${!state.simulation.running ? " · 已暫停" : status === "assigned" ? " · " + timeout + "s" : seconds ? " · " + seconds + "s" : ""}</button>` : ""}
  </section>`;
}

function center(state) {
  const {member, tasks, doctor, offers} = state;
  if (doctor) return `<section class="panel stack"><h2>${locationName(doctor.location)} · 自動診療</h2>
    <p>${doctorDuty[doctor.duty] || patientStatus[doctor.duty] || doctor.duty}</p>
    ${state.cases.map(p => `<p>${p.code} · ${patientStatus[p.status]}</p>`).join("")}</section>`;
  const choices = offers.map(o => `<button class="secondary" data-claim="${o.id}" data-kind="${o.kind}"
    data-lease="${o.lease}" data-destination="${o.destination}">P${o.priority} · ${kindName[o.kind]} ${o.patient} → ${locationName(o.destination)}</button>`).join("");
  return tasks.map(t => work(t, state)).join("") || `<section class="panel stack">${state.mine && member.mode === "Manual" ?
    "<h2>可領任務</h2>" + (choices || "<p>等待符合優先權與資源條件的工作。</p>") :
    "<p>目前待命，等待中央派工。</p>"}</section>`;
}

function updatePersonal(state) {
  const {member, doctor, tasks, alerts, duty} = state;
  const summary = t => `#${t.id} · ${kindName[t.kind]} ${t.patient || ""} · ${t.claimed ? "自主領單" : "中央派工"}`;
  $("#attributes").innerHTML = `<section class="panel stack"><h2>${escapeHtml(member.display_id || role)} · ${member.mode || "Auto"}</h2>
    <p>${locationName(member.location)} · ${member.status === "busy" ? "值勤中" : "待命"}</p>
    ${tasks.map(t => `<p>${summary(t)} · ${taskStatus[t.status]} → ${locationName(t.park_destination || t.destination || t.location)} ${t.trolley || ""}</p>`).join("")}
    ${doctor ? center(state) : ""}</section>`;
  $("#inbox").innerHTML = `<h2>值勤通知</h2>${tasks.map(t => `<p>${summary(t)} · ${taskStatus[t.status]}</p>`).join("")}
    ${alerts.map(e => `<p>${escapeHtml(e.message)}</p>`).join("") || "<small>尚無新訊息</small>"}`;
  $("#journal").innerHTML = `<h2>本場值勤紀錄</h2>${(doctor ?
    state.primary_cases.map(p => `<p>${p.code} · ${patientStatus[p.status]}</p>`) :
    duty.map(t => `<p>${summary(t)} · ${locationName(t.location)}</p>`)).join("") || "<p>尚無完成紀錄</p>"}`;
}

function render(state) {
  current = state;
  personal(state, state.role === role ? role : null);
  if (state.member && state.role === role) updatePersonal(state);
  if (!state.authenticated) {
    identity.innerHTML = "";
    currentRole = "";
  } else if (state.roles?.length) {
    if (!state.roles.includes(role)) {
      role = state.roles.includes("N03") ? "N03" : state.roles[0];
      sessionStorage.setItem("er-role", role);
      feed.start();
      return;
    }
    const identityKey = JSON.stringify([role, state.instance, state.roles, state.taken, state.member?.control_version, state.mine, state.simulation?.configured, state.presenting]);
    if (currentRole !== identityKey) {
      identity.innerHTML = `<section class="panel stack">
        <h2 class="identity-heading">目前身分：${role} ${roleName(role)}</h2>
        <div class="role-controls"><label>切換角色<select id="role">
          ${state.roles.map(id => `<option ${id === role ? "selected" : ""} value="${id}">${id} ${roleName(id)}${state.taken?.includes(id) ? " · 已接管" : ""}</option>`).join("")}
        </select></label><button id="logout" class="secondary">登出</button></div>${controls(state)}</section>`;
      currentRole = identityKey;
    }
  }

  let markup;
  if (!state.authenticated) {
    markup = `<section class="panel"><h2>院內登入</h2><form class="stack" data-action="login">
      <label>帳號<input name="username" autocomplete="username" required></label>
      <label>密碼<input type="password" name="password" autocomplete="current-password" required></label>
      <button>登入</button></form>
      ${state.guests_open ? '<button id="join-guest" class="secondary">訪客加入護理團隊</button>' : ""}</section>`;
  } else if (!state.online || state.role !== role) {
    markup = '<section class="panel">等待 RPi 同步醫護任務。</section>';
  } else {
    markup = state.presenting || state.member.controlled || state.guest ? center(state) : state.tasks.map(task => taskCard(task, state)).join("") + triagePanel(state) +
      reviewPanel(state) + roomPanel(state) + primaryPanel(state);
    if (state.suspended.length)
      markup += `<section class="panel"><h2>任務搶占通知</h2>${state.suspended.map(task =>
        `<p>#${task.id} ${kindName[task.kind]}・${taskStatus[task.status]}（緊急任務 #${task.interrupted_by}）</p>`).join("")}</section>`;
    if (role.startsWith("D") && !state.room && !state.presenting)
      markup += '<section class="panel"><h2>支援待命</h2><p class="muted">支援任務指派後會顯示在這裡。</p></section>';
    if (state.demo && !state.guest && !state.presenting) markup += `<section class="panel"><details id="demo"><summary>展示控制</summary><div class="stack">
      <p class="muted">載入場景會清除目前的展示資料。</p><div class="buttons">
      <button class="secondary" data-demo="consult">載入 P08 看診與求助</button>
      <button class="secondary" data-demo="routine">載入 P07 一般看診</button>
      <button class="secondary" data-demo="transport">載入 P07 推床展示</button>
      <button class="secondary" data-demo="preempt">載入搶占</button>
      <button class="secondary" data-demo="bell">模擬候診區 A 按鈴</button></div></div></details></section>`;
  }
  if (markup === lastMarkup) return;
  const open = new Set($$("details[open]", content).map(el => el.id || el.dataset.case));
  const forms = $$("form", content).map(form => [form.dataset, new FormData(form)]);
  content.innerHTML = markup;
  for (const details of $$("details", content))
    details.open = open.has(details.id || details.dataset.case);
  for (const form of $$("form", content)) {
    const previous = forms.find(([data]) => ["action", "id", "lease", "step"].every(name => data[name] === form.dataset[name]));
    if (!previous) continue;
    for (const el of form.elements) {
      if (!el.name || el.type === "password") continue;
      const value = previous[1].get(el.name);
      if (el.type === "checkbox") el.checked = value === "on";
      else if (el.type !== "select-one" || [...el.options].some(option => option.value === value))
        el.value = value ?? "";
    }
    showSurgeryUrgency(form);
  }
  lastMarkup = markup;
}

const feed = stream("staff", render, () => role, status => { connected = status === "online"; });
setInterval(() => {
  if (connected && !busy && current?.mine && current.role === role)
    request(endpoint, command("heartbeat")).catch(() => feed.refresh());
}, 4000);
async function release() {
  if (current?.mine && current.role === role) {
    try { await request(endpoint, command("Auto")); }
    catch { notice("連線中斷，控制權將在租約到期後交回。", true); }
  }
}
window.addEventListener("pagehide", () => {
  connected = false;
  if (current?.mine && current.role === role)
    fetch(endpoint, { method: "POST", keepalive: true, headers: {"Content-Type":"application/json"},
      body: JSON.stringify(command("Auto")) }).catch(() => {});
});
window.addEventListener("pageshow", e => { if (e.persisted) feed.start(); });
feed.start();

async function run(url, body, restart = false, message = "") {
  if (busy) return;
  busy = true;
  notice();
  try {
    await request(url, body);
    if (restart) await feed.start();
    else await feed.refresh();
    if (message) notice(message);
  } catch (error) {
    notice(error.message, true);
    await feed.refresh();
  } finally {
    busy = false;
  }
}

identity.addEventListener("change", async (event) => {
  if (event.target.id !== "role") return;
  const target = event.target.value;
  await release();
  role = target;
  sessionStorage.setItem("er-role", role);
  notice();
  content.innerHTML = '<section class="panel">正在載入角色任務…</section>';
  lastMarkup = "";
  feed.start();
});
identity.addEventListener("click", async (event) => {
  if (event.target.id === "logout") {
    await release();
    run("/api/staff/logout", {}, true);
  }
  const mode = event.target.dataset.mode;
  if (mode && current?.member && current.role === role)
    run(endpoint, command(mode, {display_id: $("#player-name").value}));
});
content.addEventListener("change", event => {
  if (event.target.name === "outcome") showSurgeryUrgency(event.target.form);
});
content.addEventListener("submit", (event) => {
  event.preventDefault();
  const form = event.target;
  const data = Object.fromEntries(new FormData(form));
  const { action, id, lease, step, instance } = form.dataset;
  if (action === "login") run("/api/staff/login", data, true);
  if (action === "task") run(`/api/staff/task/${id}`, {
    role, instance, lease: Number(lease), action: step, patient: Number(data.patient || 0),
    level: Number(data.level || 0), needs_bed: data.needs_bed === "on", needs_er: data.needs_er === "on",
    assessment: data.assessment || "none", needs_stretcher: data.needs_stretcher === "on"
  });
  if (action === "triage") run(`/api/staff/triage/${id}/start`, { role, instance });
  if (action === "visit") run(`/api/staff/visit/${id}`, {
    role, action: step, outcome: data.outcome || "leave", surgery_urgency: Number(data.surgery_urgency || 2)
  });
  if (action === "bed") run(`/api/staff/bed/${id}/release`, { role });
  if (action === "review") run(`/api/staff/review/${id}`, {
    role, instance, lease: Number(lease), review_id: Number(form.dataset.reviewId), action: step,
    outcome: data.outcome || "continue"
  });
});
content.addEventListener("click", (event) => {
  if (event.target.id === "join-guest") return run("/api/staff/join", {}, true);
  const data = event.target.dataset;
  if (current?.mine && current.role === role && (data.claim || data.confirm)) {
    return run(endpoint, command(data.claim ? "claim" : "confirm", {
      target: Number(data.claim || data.confirm), lease: Number(data.lease),
      phase: data.kind || data.phase, destination: data.destination || "",
    }));
  }
  const scenario = event.target.closest("[data-demo]")?.dataset.demo;
  if (scenario === "bell") run("/api/demo/bell", {}, false, "RPi 已收到候診區 A 的求助鈴。");
  else if (scenario) run("/api/demo/load", { scenario }, false, "已載入展示場景。");
});
