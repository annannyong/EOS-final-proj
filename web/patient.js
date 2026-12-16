import { chart } from "./mobile.js";
import { createCalls } from "./shared.js";
import { stretcherWait, taskWait, $, careEvent, conditionStatus, doctorDuty, escapeHtml, locationName, notice, patientStatus, pill, request,
  stream, taskStatus } from "./shared.js";

const calls = createCalls();
const content = $("#content");
let lastMarkup = "";
let busy = false;

function waitLabel(seconds) {
  return `${Math.floor(seconds / 60)} 分 ${seconds % 60} 秒`;
}

function updateWait(label, milliseconds) {
  const clock = $(`[data-wait="${label}"]`);
  if (clock) clock.textContent = waitLabel(Math.floor(milliseconds / 1000));
}

function rescueMarkup(task) {
  if (!task) return "";
  const titles = {
    queued: "已通報，等待人員接手",
    assigned: "已通報，等待護理師接單",
    en_route: "護理師已接單，正在前往",
    arrived: "醫護已抵達，正在評估",
    done: "護理師已完成評估"
  };
  const step = ["queued", "assigned", "en_route", "arrived", "done"].indexOf(task.status);
  const steps = [["已通報", [0, 1]], ["已有人接單", [2]], ["醫護已抵達", [3]], ["已完成", [4]]];
  return `<details class="panel aid" id="help-progress"><summary>查看求助進度</summary>
    <p>RPi 已收件 #${task.id} · ${task.nurse || "待派工"}</p><p><strong>${titles[task.status] || taskStatus[task.status]}</strong>｜${locationName(task.location)}</p>
    ${task.wait_reason && taskWait[task.wait_reason] ? `<p>${taskWait[task.wait_reason]}</p>` : ""}
    <ol class="task-steps">${steps.map(([label, indexes]) =>
      `<li class="${indexes.includes(step) ? "current" : ""}">${label}</li>`).join("")}</ol></details>`;
}

function render(state) {
  chart(state);
  if (state.patient) calls(state, [state.patient]);
  if (!state.online) {
    if (!$(".case-id", content))
      content.innerHTML = '<section class="panel">等待 RPi 同步。掛號及求助需由 RPi 確認。</section>';
    lastMarkup = "";
    return;
  }
  const { patient, task, nursing, transport, queue } = state;
  const timing = patient?.timing;
  const queueName = { general: "一般候診", er: "急救等待", or: "手術等待" };
  const liveTask = task && task.status !== "done";
  const status = patient?.ambulance && !patient.ambulance_triaged ?
    (patient.status === "triaging" ? "救護車入口檢傷中" : "救護車入口等候接駁") :
    patient?.emergency_state ? patientStatus[patient.emergency_state] :
    patient?.status === "bed_reserved" && transport?.status === "en_route" ? "護理師前往中" :
      patient?.status === "triaging" && patient.destination ? "已叫號・前往檢傷" : patientStatus[patient?.status];
  const markup = patient ? `
    <section class="panel stack">
      ${patient.status === "discharged" ? "<p>已離院 · 請到「病歷」查看結算</p>" : ""}
      <div class="case-heading"><div><p class="muted">病患編號</p><p class="case-id">${patient.code}</p></div>${pill(status)}${["wait_bed", "wait_recovery"].includes(patient.status) ?
        pill("等留觀床", "warn") : patient.waiting_for_stretcher === "trolley" ? pill("等推床", "warn") : ""}</div>
      <dl class="case-details">
        <div><dt>目前位置</dt><dd>${patient.status === "discharged" ? "已離院" : locationName(patient.location)}</dd></div>
        <div><dt>${["bed_reserved", "moving_bed", "bed"].includes(patient.status) ? "目的床號" : "要去的位置"}</dt><dd>${locationName(patient.destination || (patient.status === "bed" ? patient.location : null))}</dd></div>
        <div><dt>累積一般候診</dt><dd data-wait="total-general"></dd></div>
        ${queue?.kind === "general" ? '<div><dt>本次一般候診</dt><dd data-wait="general"></dd></div>' : ""}
        ${timing?.confirmed_critical_at_ms ? '<div><dt>急救資源等待</dt><dd data-wait="er"></dd></div>' : ""}
        ${patient.surgery_urgency ? '<div><dt>手術資源等待</dt><dd data-wait="or"></dd></div>' : ""}
        <div><dt>檢傷級別</dt><dd>${patient.level && !["triage", "triaging"].includes(patient.status) ? `第 ${patient.level} 級` : "尚未完成檢傷"}</dd></div>
        ${queue ? `<div><dt>${queueName[queue.kind]}順位</dt><dd>第 ${queue.rank} 位${queue.projected_room ? `・預計 ${locationName(queue.projected_room)}` : ""}</dd></div>` : ""}
      </dl>
      ${patient.primary_doctor_id ? `<dl class="case-details">
        <div><dt>主責醫師</dt><dd>${patient.primary_doctor_id}</dd></div>
        <div><dt>首次診療醫師</dt><dd>${patient.initial_doctor_id}</dd></div>
        ${patient.rescue_doctor_id ? `<div><dt>急救醫師</dt><dd>${patient.rescue_doctor_id}</dd></div>` : ""}
        ${patient.surgeon_id ? `<div><dt>手術醫師</dt><dd>${patient.surgeon_id}</dd></div>` : ""}
        <div><dt>負責護理師</dt><dd>${patient.assigned_nurse_id || "—"}</dd></div>
        <div><dt>病況</dt><dd>${conditionStatus[patient.condition_status]}</dd></div>
        ${patient.follow_up ? `<div><dt>複診</dt><dd>${doctorDuty[patient.follow_up.stage] || "等待醫師"} ${patient.follow_up.doctor || ""}</dd></div>` : ""}
        ${patient.observation.active ? `<div><dt>已留觀</dt><dd data-wait="observation"></dd></div>
          <div><dt>上次巡房</dt><dd data-wait="last-round">${patient.observation.last_round_at_ms ? "" : "尚未巡房"}</dd></div>
          <div><dt>下次巡房</dt><dd data-wait="next-round"></dd></div>` : ""}
      </dl>` : ""}
      ${transport?.destination && !["bed_reserved", "moving_bed"].includes(patient.status) ?
        `<p class="call">轉送目的地 ${locationName(transport.destination)}・${patientStatus[patient.status]}</p>` : ""}
      ${patient.status === "called" ? `<p class="call">請至${locationName(patient.destination)}，由醫師確認開始看診。</p>` : ""}
      ${patient.status === "triaging" && patient.destination ?
        `<p class="muted">已叫號，請前往 ${locationName(patient.destination)}。</p>` : ""}
      ${patient.waiting_for_stretcher ? `<p class="muted">${stretcherWait[patient.waiting_for_stretcher]}</p>` : ""}
      ${patient.trolley ? `<p class="muted">目前使用 ${patient.trolley} 推床。</p>` : ""}
      ${patient.status === "triage" && !patient.ambulance ? '<p class="muted">請在候診區等候檢傷叫號。</p>' : ""}
      ${patient.status === "waiting" ? '<p class="muted">請留意診間叫號。</p>' : ""}
      ${patient.status === "wait_bed" ? '<p class="muted">請在目前位置等候床位。</p>' : ""}
      ${patient.status === "bed_reserved" ? `<p class="call">床位已預留${transport?.waiting_for_trolley
        ? "，等待推床。" : transport?.nurse ? `，由 ${transport.nurse} 接送。` : "，等待護理師派工。"}</p>` : ""}
      ${patient.status === "moving_bed" ? '<p class="call">移動中，入住由護理師確認。</p>' : ""}
      ${patient.status === "discharged" ? state.public ? "" : '<button data-action="new" class="secondary">開始新掛號</button>' :
        liveTask ? '<button data-action="progress" class="secondary">查看求助進度</button>' :
          '<button data-action="help" class="danger">緊急求助 SOS</button>'}
      ${!state.public && patient.status !== "discharged" ? nursing ? `<p>一般護理求助・${taskStatus[nursing.status]}</p>` :
        '<button data-action="nursing" class="secondary">一般護理求助</button>' : ""}
    </section>${rescueMarkup(task)}${patient.care_history.length ? `<details id="patient-care" class="panel">
      <summary>照護與交接紀錄</summary><ol>${patient.care_history.map(entry =>
        `<li>${careEvent[entry.event]}・${entry.actor || "—"}・${locationName(entry.location)}</li>`).join("")}</ol></details>` : ""}` :
    state.registration_open === false ? '<section class="panel">本場暫停掛號，請等候主持人開放。</section>' :
    `<section class="panel"><h2>新增掛號</h2>
      <form id="registration" class="stack">
        <small>僅限虛構資料，請勿填寫真實姓名或病歷。</small>
        <label>角色暱稱（選填）<input name="display_id" maxlength="16" placeholder="留空使用系統編號"></label>
        ${state.public ? '<input type="hidden" name="symptoms" value="模擬主訴"><p>系統會配發虛構主訴。</p>' : '<label>症狀描述<textarea name="symptoms" maxlength="120" required placeholder="例如：頭暈、胸悶"></textarea></label>'}
        <label>候診位置<select name="location" required><option value="">請選擇位置</option><option value="A">候診區 A</option></select></label>
        <button>確認掛號</button>
      </form></section>
      ${state.demo ? `<section class="panel"><h2>展示案件</h2><div class="buttons">
        ${["P08", "P06", "P07"].map(code =>
          `<button class="secondary" data-action="claim" data-code="${escapeHtml(code)}">開啟 ${code}</button>`).join("")}
      </div></section>` : ""}`;
  if (markup !== lastMarkup) {
    const open = $("#help-progress")?.open;
    const careOpen = $("#patient-care")?.open;
    const draft = $("#registration");
    const values = draft ? new FormData(draft) : null;
    content.innerHTML = markup;
    const replacement = $("#registration");
    if (replacement && values) {
      replacement.elements.display_id.value = values.get("display_id");
      replacement.elements.symptoms.value = values.get("symptoms");
      replacement.elements.location.value = values.get("location");
    }
    if (task && (open || liveTask)) $("#help-progress").open = true;
    if (careOpen && $("#patient-care")) $("#patient-care").open = true;
    lastMarkup = markup;
  }
  if (timing) {
    updateWait("total-general", timing.total_general_wait_ms);
    updateWait("general", timing.general_wait_ms);
    updateWait("er", timing.er_wait_ms);
    updateWait("or", timing.or_wait_ms);
  }
  if (patient?.observation.active) {
    const time = patient.observation;
    updateWait("observation", time.elapsed_ms);
    if (time.last_round_at_ms) updateWait("last-round", time.last_round_ago_ms);
    if (time.overdue) $('[data-wait="next-round"]').textContent = "巡房逾時";
    else updateWait("next-round", Math.max(0, time.next_round_in_ms));
  }
}

const feed = stream("patient", render);
feed.start();

async function run(url, body, restart = false) {
  if (busy) return;
  busy = true;
  notice();
  try {
    await request(url, body);
    if (restart) await feed.start();
    else await feed.refresh();
  } catch (error) {
    notice(error.message, true);
    await feed.refresh();
  } finally {
    busy = false;
  }
}

content.addEventListener("submit", (event) => {
  event.preventDefault();
  run("/api/patient/register", Object.fromEntries(new FormData(event.target)));
});
content.addEventListener("click", (event) => {
  const button = event.target.closest("button[data-action]");
  if (!button) return;
  if (button.dataset.action === "help") run("/api/patient/help", {});
  if (button.dataset.action === "nursing") run("/api/patient/nursing-help", {});
  if (button.dataset.action === "new") run("/api/patient/new", {}, true);
  if (button.dataset.action === "claim") run(`/api/demo/claim/${button.dataset.code}`, {}, true);
  if (button.dataset.action === "progress") {
    const progress = $("#help-progress");
    progress.open = true;
    progress.scrollIntoView({ block: "nearest" });
    $("summary", progress).focus();
  }
});
