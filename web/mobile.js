import { $, $$, escapeHtml as esc, locationName, patientStatus, careEvent, taskStatus } from "./shared.js";
import { createFloor } from "./floor.js";

const patientView = document.body.dataset.view === "patient";
const tabs = $("#tabs");
let tab = patientView ? "avatar" : "content";
const labels = patientView ? { avatar: "我的角色", content: "就醫進度", journal: "病歷", inbox: "通知" } :
  { avatar: "我的角色", content: "任務中心", inbox: "通知", journal: "紀錄" };
tabs.innerHTML = Object.entries(labels).map(([id, text]) =>
  `<button data-tab="${id}">${text}</button>`).join("");
let current, floor, loading, following;

function show() {
  const enabled = !!current;
  tabs.hidden = !enabled;
  for (const button of $$("button", tabs)) {
    const id = button.dataset.tab;
    button.setAttribute("aria-pressed", tab === id);
    $("#" + id).hidden = enabled ? tab !== id && !(patientView && id === "content" && tab === "avatar") : id !== "content";
  }
  if (enabled && tab === "avatar") updateFloor();
}
tabs.onclick = event => {
  if (!event.target.dataset.tab) return;
  tab = event.target.dataset.tab;
  show();
};

async function updateFloor() {
  if (!floor) {
    if (loading) return;
    loading = true;
    try {
      const response = await fetch("/api/floor-plan");
      if (!response.ok) throw new Error();
      const host = $("#personal-floor");
      host.innerHTML = `<div class="map-scroll">${await response.text()}</div>
        <select id="motion-mode" hidden></select><span id="nurse-status" hidden></span>`;
      for (const [id, prefix, count] of [["beds", "B", 10], ["waiting-bays", "W", 10], ["parking-slots", "T", 10]]) {
        $("#" + id).innerHTML = Array.from({length: count}, (_, i) =>
          `<span class="map-slot">${prefix}${String(i + 1).padStart(2, "0")}</span>`).join("");
      }
      floor = createFloor();
    } catch {
      $("#personal-floor").textContent = "地圖載入失敗，將於下次同步重試。";
    } finally { loading = false; }
  }
  if (!current || !floor) return;
  floor.update(current.map);
  floor.setCase(following, new Set([following, ...current.map.tasks.flatMap(t => [t.nurse, t.patient, t.trolley])]), "follow");
}

export function personal(state, id) {
  if (!state.online) {
    floor?.update({ online: false });
    return;
  }
  current = id && state.map ? state : null;
  following = id;
  show();
}

const duration = ms => Math.floor(ms / 60000) + " 分 " + Math.floor(ms / 1000 % 60) + " 秒";
export function chart(state) {
  const {patient: p, queue: q, task} = state;
  personal(state, p?.code);
  if (!p) return;
  const waiting = q?.kind === "general";
  const next = waiting && q.effective_priority > 3 ? state.aging_interval - q.wait_seconds % state.aging_interval : null;
  const anxiety = Math.min(100, 10 + Math.floor(p.wait_seconds / 3) + (p.emergency_state ? 35 : 0));
  const discomfort = p.status === "discharged" ? 5 : Math.min(100, (6 - (p.level || 4)) * 14 + (p.emergency_state ? 24 : 0));
  const gauge = (label, n) => `<label>${label} ${n}% <meter min="0" max="100" value="${n}"></meter></label>`;
  const name = `${esc(p.display_id)} · ${p.code}`;
  $("#attributes").innerHTML = `<section class="panel stack">
    <div class="case-heading"><strong>${name}</strong><span>${locationName(p.location)} · ${patientStatus[p.status]}</span></div>
    <div class="feelings">${gauge("焦慮", anxiety)}${gauge("不適", discomfort)}</div>
    <small>角色心情為虛構數值，不影響派工。</small>
    <p>檢傷　初始 ${p.initial_level || "—"} ／ 目前 ${p.initial_level ? p.level : "—"}　候診 ${duration(p.timing.total_general_wait_ms)}</p>
    <p>Effective Priority　${waiting ? "P" + q.effective_priority : "—"}　Aging ×${p.aging_count}
    ${next ? " · 下次 " + next + " 秒" : ""}</p>
    <small>Aging 只調整候診順位，病況與檢傷等級另行評估。</small></section>`;
  const events = p.care_history.map(e => e.event);
  const treated = events.includes("consultation") || events.includes("resuscitation") || events.includes("surgery");
  const done = p.status === "discharged";
  const result = events.includes("surgery") ? "模擬外傷・手術後照護" :
    events.includes("resuscitation") ? "模擬急性發作・急救後評估" :
    ["模擬疲勞症候群", "模擬輕度不適", "模擬肌肉拉傷"][p.id % 3];
  $("#journal").innerHTML = `<h2>虛構病歷 · ${name}</h2><p>主訴　${esc(p.symptoms)}</p>
    <p>處置　${patientStatus[p.status]} · ${p.primary_doctor_id || "待指派醫師"}</p>
    <p>虛構診斷　${treated && !["consulting","surgery","resuscitating"].includes(p.status) ? result : "等待診療完成"}</p>
    <ol><li>掛號 · ${p.code}</li>${p.initial_level ? "<li>首次檢傷 · 第 " + p.initial_level + " 級</li>" : ""}
    ${p.care_history.map(e => `<li>${careEvent[e.event] || e.event} · ${e.actor || "—"} · ${locationName(e.location)}</li>`).join("")}</ol>
    ${done ? `<h2>離院結算</h2><p>就醫 ${duration(p.visit_ms)} · 一般候診 ${duration(p.timing.total_general_wait_ms)}</p>
      <p>SOS ×${p.sos_count} · Aging ×${p.aging_count}</p><p>${["Event Queue", p.call_sequence && "Priority Scheduling",
        p.aging_count && "Bounded Aging", events.includes("transport_delivered") && "Resource Reservation",
        events.includes("round_started") && "Software Timer", task?.preempted_task && "Preemption"].filter(Boolean).join(" · ")}</p>` : ""}
    <small>僅供教學模擬，請勿提供真實醫療資訊。</small>`;
  $("#inbox").innerHTML = `<h2>就醫通知</h2><p>${name} · ${patientStatus[p.status]}</p>
    ${p.called_room ? `<p>最近叫號 · ${locationName(p.called_room)}</p>` : ""}
    ${task ? `<p>Core 已收到 SOS #${task.id} · ${task.nurse || "等候派工"} · ${taskStatus[task.status]}</p>` : ""}
    <p>累計 Aging ${p.aging_count} 次 · SOS ${p.sos_count} 次</p>`;
}
