import { $, $$, doctorDuty, escapeHtml, kindName, locationName, patientStatus, stretcherWait, taskStatus, taskWait } from "./shared.js";

const personPattern = /\b[PSND]\d{2,}\b/g;
const priorities = { claim: 3, call: 3, aging: 3, protection: 3, release: 1, timeout: 3, congestion: 3, scenario: 3, ambulance: 3, rescue: 3, preempt: 3, care: 2, handoff: 1,
  reservation: 2, resume: 2, controller: 2, resource: 1 };
const resourceLabels = { reserved: "已預留", occupied: "已占用", resuscitating: "急救中",
  surgery: "手術中", emergency: "緊急占用", occupied_waiting: "候診占用",
  occupied_consultation: "診間占用", parked_corridor: "走廊暫放" };

export function createCaseView(floor) {
  const form = $("#case-search");
  const camera = $("#case-camera");
  const details = $("#case-details");
  const hint = $("#case-hint");
  const hud = $("#simulation-hud");
  const status = $("#case-status");
  let state, scene, person, priorSim, priorKey, priorResult;
  let people = new Map(), tasks = [], seenEvent = 0, pending = [], activeHint;
  let hudTimer, hintTimer;
  let detailsMarkup = "", peopleKey = "";

  function ids(message) {
    const found = message.match(personPattern) || [];
    for (const match of message.matchAll(/#(\d+)/g)) {
      const task = tasks.find(item => item.id === Number(match[1]));
      if (task) found.push(task.patient, task.nurse);
    }
    return [...new Set(found.filter(id => people.has(id)))];
  }

  function links(peopleIds) {
    return peopleIds.map(id => `<button type="button" class="case-link" data-select-case="${id}">${id}</button>`).join("");
  }

  function draw() {
    const selected = people.get(person);
    const related = new Set(selected ? [person] : []);
    const caseTasks = selected ? tasks.filter(task =>
      task.patient === person || task.nurse === person || (task.suspended_nurse && person ===
        `N${String(task.suspended_nurse).padStart(2, "0")}`)) : [];
    if (selected?.review?.patient_id) {
      const patient = state.patients.find(p => p.id === selected.review.patient_id);
      if (patient) related.add(patient.code);
    }
    if (person === "死神" && selected.target) {
      const target = state.patients.find(p => p.id === selected.target);
      if (target) related.add(target.code);
    }
    const pairedTasks = new Set(caseTasks.flatMap(task => [task.preempted_task, task.interrupted_by]).filter(Boolean));
    for (const task of tasks) {
      if (pairedTasks.has(task.id) && !caseTasks.includes(task)) caseTasks.push(task);
    }
    const active = caseTasks.filter(task => task.status !== "done");
    const resourceIds = new Set();
    for (const task of active) {
      for (const id of [task.patient, task.nurse, task.carrier]) if (id) related.add(id);
      if (task.suspended_nurse) related.add(`N${String(task.suspended_nurse).padStart(2, "0")}`);
      for (const id of [task.location, task.destination, task.trolley, task.park_destination]) if (id) resourceIds.add(id);
    }
    const patients = state?.patients || [];
    const resources = state ? [...state.rooms, ...state.resources, ...state.beds, ...state.waiting_bays, ...state.trolleys] : [];
    for (const item of resources) {
      const patient = patients.find(p => p.id === item.patient_id);
      if (item.doctor === person || (patient && related.has(patient.code))) {
        if (item.doctor) related.add(item.doctor);
        if (patient) related.add(patient.code);
        resourceIds.add(item.id || item.location);
      }
    }
    const allocations = resources.filter(item => resourceIds.has(item.id || item.location));
    for (const id of resourceIds) related.add(id);
    for (const node of $$("#floor [data-bed], #floor [data-care-slot], #floor [data-waiting-bay], #floor [data-parking-slot], #floor [data-location], #floor [data-corridor-bay]")) {
      const data = node.dataset;
      const id = data.bed || data.careSlot || data.waitingBay || data.parkingSlot || data.location || data.corridorBay;
      node.classList.toggle("case-highlight", Boolean(selected && related.has(id)));
    }
    floor.setCase(person, related, camera.value);
    camera.disabled = $("#case-clear").disabled = !selected;
    details.hidden = !selected;
    if (!selected) {
      detailsMarkup = details.innerHTML = "";
      return;
    }
    const task = active.find(item => item.nurse === person) || active[0];
    const stageOnMap = floor.stage(person);
    const location = selected.kind === "nurse" && stageOnMap === "arrived" ? task?.location : selected.location;
    const motion = selected.movement || selected.return_movement;
    const destination = motion?.to || selected.destination || task?.destination ||
      (selected.kind === "nurse" && task?.status === "en_route" ? task.location : null);
    const mode = { tracking: "自動追蹤", patrol: "巡遊", manual: "手動" };
    const stage = patientStatus[selected.status] || taskStatus[selected.status] || mode[selected.mode] ||
      doctorDuty[selected.duty] || (selected.status === "available" ? "可派工" : selected.status) || "—";
    const position = floor.casePosition(person);
    const point = position && position.every(Number.isFinite) ? ` (${position.map(n => n.toFixed(1)).join(", ")})` : "";
    const waiting = stretcherWait[selected.waiting_for_stretcher] || taskWait[task?.wait_reason];
    const caseTaskIds = new Set(caseTasks.map(item => item.id));
    const events = state.events.filter(event => ids(event.message).includes(person) ||
      [...event.message.matchAll(/#(\d+)/g)].some(match => caseTaskIds.has(Number(match[1])))).slice(0, 5);
    const rows = caseTasks.slice(0, 8).map(item => {
      const next = tasks.find(other => other.id === item.interrupted_by || other.preempted_task === item.id);
      const elapsed = ((item.finished_ms < 0 ? state.clock_ms : item.finished_ms) - item.created_ms) / 1000;
      const interruption = item.preempted_task ? `｜中斷原任務 #${item.preempted_task}` :
        next ? `｜緊急任務 #${next.id}（P${next.priority}）` : "";
      const nurse = item.nurse || (item.suspended_nurse ? `N${String(item.suspended_nurse).padStart(2, "0")}` : "");
      return `<li>#${item.id} ${kindName[item.kind]} · ${taskStatus[item.status]} · ${elapsed.toFixed(0)} 秒
        ${nurse} ${interruption}</li>`;
    }).join("");
    const markup = `<p><strong>${person} ${escapeHtml(selected.display_id)}</strong> ${selected.mode || ""} · ${escapeHtml(stage)} · 位置 ${escapeHtml(location ? locationName(location) : "平面圖")}${point}
      ${destination ? ` → ${escapeHtml(locationName(destination))}` : ""}
      ${waiting ? ` · ${escapeHtml(waiting)}` : ""}</p>
      <div class="case-links">${links([...related].filter(id => id !== person && people.has(id)))}</div>
      ${allocations.length ? `<p>資源 ${allocations.map(item =>
        `${item.id || item.location} ${resourceLabels[item.status] || ""}`).join(" · ")}</p>` : ""}
      ${rows ? `<ul aria-label="相關任務時間軸">${rows}</ul>` : ""}
      ${events.length ? `<ul aria-label="相關事件">${events.map(event => `<li>${escapeHtml(event.message)}</li>`).join("")}</ul>` : ""}`;
    if (markup !== detailsMarkup) {
      details.innerHTML = markup;
      detailsMarkup = markup;
    }
    for (const row of $$("[data-timeline-task]"))
      row.classList.toggle("case-highlight", caseTasks.some(item => item.id === Number(row.dataset.timelineTask)));
  }

  function select(id, reveal = false) {
    if (!people.has(id)) {
      status.textContent = "目前找不到此人物";
      return;
    }
    if (!person || (reveal && camera.value === "overview")) camera.value = "focus";
    person = id;
    form.elements.person.value = id;
    status.textContent = "";
    draw();
    if (reveal) $("#floor").parentElement.scrollIntoView({ block: "nearest" });
  }

  function clear(message = "") {
    person = "";
    form.reset();
    camera.value = "overview";
    status.textContent = message;
    draw();
  }

  form.addEventListener("submit", event => {
    event.preventDefault();
    const query = form.elements.person.value.trim().toUpperCase();
    const matches = [...people].filter(([, p]) => p.display_id?.toUpperCase() === query || String(p.id) === query);
    if (!people.has(query) && matches.length > 1) {
      status.textContent = "同名角色，請選擇編號 " + matches.map(([id]) => id).join("、");
      return;
    }
    select(people.has(query) ? query : matches[0]?.[0] || query);
  });
  camera.addEventListener("change", draw);
  $("#case-clear").addEventListener("click", () => clear());
  document.addEventListener("click", event => {
    const button = event.target.closest("[data-select-case], #floor [data-case-actor]");
    const id = button?.dataset.selectCase || button?.dataset.caseActor;
    if (id) select(id, Boolean(button.dataset.selectCase));
  });

  function showHint() {
    activeHint = pending.shift();
    hint.classList.toggle("active", Boolean(activeHint));
    if (!activeHint) return;
    hint.textContent = activeHint.text;
    hintTimer = setTimeout(showHint, 4000);
  }

  function enqueue(text, priority) {
    if (!text || activeHint?.text === text || pending.some(item => item.text === text)) return;
    pending.push({ text, priority });
    pending.sort((a, b) => b.priority - a.priority);
    pending = pending.slice(0, 4);
    if (!activeHint) showHint();
  }

  function update(snapshot) {
    if (!snapshot.online) {
      status.textContent = "連線中斷，等待同步";
      return;
    }
    state = snapshot;
    tasks = [...state.tasks, ...state.history];
    people = new Map([...state.patients.filter(p => p.status !== "discharged").map(p => [p.code, p]),
      ...state.staff.filter(member => member.status !== "disabled").map(member => [member.id, member])]);
    if (state.controller?.visible) people.set("死神", state.controller);
    const key = JSON.stringify([...people].map(([id, p]) => [id, p.display_id]));
    if (key !== peopleKey) {
      $("#case-people").innerHTML = [...people.keys()].map(id => `<option value="${id}">${escapeHtml(people.get(id).display_id)}</option>`).join("");
      peopleKey = key;
    }
    const identity = `${state.instance}:${state.scene}`;
    const changed = identity !== scene;
    if (changed) {
      scene = identity;
      person = "";
      form.reset();
      camera.value = "overview";
      status.textContent = "";
      seenEvent = state.events[0]?.id || 0;
      priorSim = priorKey = priorResult = undefined;
      clearTimeout(hintTimer);
      pending = [];
      showHint();
      const phaseEvent = state.simulation.phase && state.events.find(event =>
        event.kind === "scenario" && event.message.startsWith("H・"));
      if (phaseEvent) enqueue(phaseEvent.message, 3);
    } else if (person && !people.has(person)) clear("追蹤人物已離場");
    else status.textContent = "";

    const fresh = state.events.filter(event => event.id > seenEvent).reverse();
    seenEvent = state.events[0]?.id || 0;
    for (const event of fresh) {
      if (priorities[event.kind] && event.kind !== "controller") enqueue(event.message, priorities[event.kind]);
      if (event.kind === "simulation" && event.message.includes("接管")) enqueue(event.message, 2);
      if (event.kind === "schedule" && /^([PS]\d+｜.*緊急評估|.*急救床滿載)/.test(event.message))
        enqueue(event.message, 3);
    }
    const control = state.controller;
    if (control && !changed) {
      const keyEvent = control.last_key;
      if (keyEvent && keyEvent.event_id !== priorKey && ["3", "5", "7", "A"].includes(keyEvent.key)) {
        const target = state.patients.find(p => p.id === control.target)?.code;
        const messages = { no_target: "死神沒有有效目標", selected: `死神目標 ${target || "—"}`,
          tracking: `自動追蹤開啟 · ${target || "—"}`, manual: "死神手動模式 · 自動追蹤關閉",
          patrol: "死神巡遊模式", out_of_range: "目標超出揮刀範圍", paused_or_hidden: "請先召喚死神並開始模擬",
          cooldown: "揮刀冷卻中", hidden: "死神未召喚", swinging: "揮刀中" };
        enqueue(messages[control.result], 3);
      }
      if (control.attack_result !== priorResult) {
        const messages = { hit: "鐮刀命中，已啟動緊急評估", miss: "鐮刀落空", cancelled: "已取消揮刀" };
        if (messages[control.attack_result]) enqueue(messages[control.attack_result], 3);
      }
    }
    priorKey = control?.last_key?.event_id;
    priorResult = control?.attack_result;
    const sim = state.simulation;
    if (!sim.configured) {
      clearTimeout(hudTimer);
      hud.classList.remove("active");
    } else if (!priorSim || priorSim.running !== sim.running || priorSim.speed !== sim.speed) {
      clearTimeout(hudTimer);
      hud.textContent = !sim.running ? "PAUSED" : priorSim && !priorSim.running ? `RESUMED · ${sim.speed}×` : `${sim.speed}× >>`;
      hud.classList.add("active");
      if (sim.running) hudTimer = setTimeout(() => hud.classList.remove("active"), 4000);
    }
    priorSim = sim;
    for (const [index, event] of state.events.entries()) {
      const row = $("#events").children[index];
      if (!row) continue;
      const focus = ids(event.message);
      if (event.kind === "reaper" && !focus.length && people.has("死神")) focus.push("死神");
      row.insertAdjacentHTML("beforeend", links(focus));
    }
    for (const task of state.tasks) {
      const row = $(`#tasks [data-task="${task.id}"]`);
      row?.insertAdjacentHTML("beforeend", links([task.patient, task.nurse].filter(id => people.has(id))));
    }
    draw();
  }

  return { update, focus: id => select(id), follow(id) { select(id); camera.value = "follow"; draw(); }, clear };
}
