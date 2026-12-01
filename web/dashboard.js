import { $, $$, escapeHtml, kindName, locationName, pill, stream, taskStatus } from "./shared.js";

const floor = $("#floor");
const nurseIds = ["N01", "N02", "N03", "N04", "N05"];
const homes = { N01: [6, 76], N02: [11, 76], N03: [16, 76], N04: [8, 89], N05: [14, 89] };
const positions = {
  A: { door: [15, 38], inside: [16, 27] },
  R1: { door: [41, 38], inside: [43, 27] },
  R2: { door: [64, 38], inside: [66, 27] },
  R3: { door: [87, 38], inside: [89, 27] },
  ER: { door: [73, 62], inside: [87, 68], lower: true },
  OR: { door: [73, 85], inside: [87, 91], lower: true },
};
for (let i = 1; i <= 10; i++) {
  const x = 29 + ((i - 1) % 5) * 8;
  const y = i <= 5 ? 73 : 89;
  positions[`B${String(i).padStart(2, "0")}`] =
    { door: [71, y], inside: [x, y], lower: true };
}

const people = new Map();
for (const id of nurseIds) {
  const element = document.createElement("div");
  element.className = `nurse ${id === "N03" ? "featured" : ""}`;
  element.dataset.nurse = id;
  element.innerHTML = `<span>${id}</span><i aria-hidden="true"></i>`;
  $("#people").append(element);
  people.set(id, { element, id, key: null, task: null, animation: null, stage: "available" });
}

function route(id, location, inside) {
  const [homeX, homeY] = homes[id];
  const { door, inside: room, lower } = positions[location] || positions.A;
  const shift = (Number(id.slice(1)) - 3) * 1.3;
  const x = door[0] + (lower ? 0 : shift);
  const points = [[homeX, homeY], [homeX, 47], [x, 47], [x, door[1]]];
  if (inside) {
    if (lower) points.push([room[0] + shift, door[1]]);
    points.push([room[0] + shift, room[1]]);
  }
  return points;
}

function place(person, [x, y]) {
  person.element.style.left = `${x}%`;
  person.element.style.top = `${y}%`;
}

function setStage(person, stage) {
  person.stage = stage;
  person.element.dataset.stage = stage;
  if (person.id === "N03") showFeatured(person);
}

function showFeatured(person) {
  const task = person.task;
  const place = locationName(task?.location);
  const action = task?.kind === "escort" ? "帶位" : "評估";
  const label = {
    available: "N03｜護理站｜可派工",
    assigned: `N03｜護理站｜待接單（${place}）`,
    en_route: `N03 前往${place}`,
    at_door: "N03｜等待醫護確認抵達",
    arrived: task?.patient ? `N03 正在${action} ${task.patient}` : "N03 已抵達｜等待確認現場病患",
    returning: "N03 返回護理站",
  }[person.stage];
  $("#nurse-status").textContent = label;
}

function animate(person, points, stage, finishedStage) {
  const lengths = points.slice(1).map(([x, y], i) =>
    Math.hypot((x - points[i][0]) * floor.clientWidth, (y - points[i][1]) * floor.clientHeight));
  const total = lengths.reduce((sum, part) => sum + part, 0);
  let distance = 0;
  const frames = points.map(([x, y], index) => {
    distance += lengths[index - 1] || 0;
    return { left: `${x}%`, top: `${y}%`, offset: distance / total };
  });
  setStage(person, stage);
  place(person, points.at(-1));
  const animation = person.element.animate(frames, {
    duration: matchMedia("(prefers-reduced-motion: reduce)").matches ? 1 : 3000,
    easing: "linear",
  });
  person.animation = animation;
  animation.onfinish = () => {
    if (person.animation !== animation) return;
    person.animation = null;
    setStage(person, finishedStage);
    if (finishedStage === "at_door" && person.task) {
      const stage = $(`[data-task="${person.task.id}"] .task-stage`);
      if (stage) stage.innerHTML = pill("等待醫護確認抵達", person.task.kind === "escort" ? "warn" : "alert");
      const alert = $(`[data-alert="${person.task.id}"] .alert-stage`);
      if (alert) alert.textContent = "等待醫護確認抵達";
    }
  };
}

function updateNurse(person, task, initial) {
  const key = task ? `${task.id}:${task.lease}:${task.status}` : "available";
  const oldTask = person.task;
  person.task = task;
  if (!initial && person.key === key) {
    if (person.id === "N03") showFeatured(person);
    return;
  }
  person.key = key;
  person.animation?.cancel();
  person.animation = null;

  if (task?.status === "assigned") {
    place(person, homes[person.id]);
    setStage(person, "assigned");
  } else if (task?.status === "en_route") {
    const points = route(person.id, task.location, false);
    if (initial || oldTask?.id !== task.id || oldTask?.status !== "assigned") {
      place(person, points.at(-1));
      setStage(person, "at_door");
    } else {
      animate(person, points, "en_route", "at_door");
    }
  } else if (task?.status === "arrived") {
    place(person, route(person.id, task.location, true).at(-1));
    setStage(person, "arrived");
  } else if (!initial && oldTask?.status === "arrived") {
    animate(person, route(person.id, oldTask.location, true).reverse(), "returning", "available");
  } else {
    place(person, homes[person.id]);
    setStage(person, "available");
  }
}

let lastInstance;
let lastRevision;
let lastScene;

function render(state) {
  if (!state.online) {
    $("#metrics").setAttribute("aria-label", "上次同步的急診概況");
    return;
  }
  $("#metrics").setAttribute("aria-label", "急診概況");
  const initial = state.instance !== lastInstance || state.scene !== lastScene;
  if (!initial && state.revision === lastRevision) return;
  lastInstance = state.instance;
  lastRevision = state.revision;
  lastScene = state.scene;

  const caseById = new Map(state.patients.map(p => [p.id, p]));
  for (const [id, person] of people)
    updateNurse(person, state.tasks.find(task => task.nurse === id), initial);

  const urgent = state.tasks.filter(task => task.kind !== "escort");
  const alertsAt = (location) => urgent.filter(task => task.location === location);
  const displayStage = (task) => people.get(task.nurse)?.stage === "at_door" ?
    "等待醫護確認抵達" : taskStatus[task.status];
  const actor = (code, type) =>
    `<span class="fixed-actor ${type}"><i aria-hidden="true"></i>${code}</span>`;
  const alertMarkup = (alerts) => alerts.map(task =>
    `<div class="callout" data-alert="${task.id}">${task.patient ? `${task.patient} 求助` : "現場求助"}｜<span class="alert-stage">${displayStage(task)}</span></div>`).join("");

  for (const room of $$("[data-location]", floor)) {
    const code = room.dataset.location;
    const alerts = alertsAt(code);
    const info = $(".room-info", room);
    room.classList.toggle("emergency", alerts.length > 0);
    if (code === "A") {
      const waiting = state.patients.filter(p => p.location === "A" && p.status !== "discharged");
      const visible = [...waiting].sort((a, b) =>
        Number(alerts.some(t => t.patient_id === b.id)) - Number(alerts.some(t => t.patient_id === a.id)));
      info.innerHTML = `<p>${waiting.length} 位等候</p>${alertMarkup(alerts)}<div>${
        visible.slice(0, 8).map(p => `<span class="chip ${alerts.some(t => t.patient_id === p.id) ? "alert" : ""}">${p.code}</span>`).join("")
      }${waiting.length > 8 ? `<span class="chip">另 ${waiting.length - 8} 位</span>` : ""}</div>`;
    } else if (code.startsWith("R")) {
      const { doctor, patient_id } = state.rooms.find(r => r.location === code);
      const patient = caseById.get(patient_id);
      const status = patient?.status === "called"
        ? `${doctor} 已叫號，等待 ${patient.code} 到達`
        : patient ? `${doctor} 正在診療 ${patient.code}` : `${doctor}｜可用`;
      room.classList.toggle("busy", Boolean(patient));
      info.innerHTML = `<p>${status}</p>${alertMarkup(alerts)}<div class="fixed-actors">
        ${actor(doctor, "doctor")}${patient?.status === "consulting" ? actor(patient.code, "patient") : ""}
        </div>`;
    } else if (code === "NS") {
      const free = state.staff.filter(s => s.kind === "nurse" && s.status === "available").length;
      info.textContent = `${free} 位護理師可派工`;
    } else {
      const resource = state.resources.find(r => r.location === code);
      const support = state.staff.filter(s => s.kind === "specialist" && s.status === "available").map(s => s.id);
      info.innerHTML = `<p>${resource?.status === "standby" ? "待命" : "使用中"}</p>
        <p>支援 ${support.join("・")}</p>${alertMarkup(alerts)}`;
    }
  }

  $("#beds").innerHTML = state.beds.map(({ location, patient_id }) => {
    const patient = caseById.get(patient_id);
    const alert = alertsAt(location).length > 0;
    return `<div class="bed ${patient ? "occupied" : ""} ${alert ? "emergency" : ""}">
      <strong>${location}</strong><small>${patient?.code || "可用"}${alert ? "・求助" : ""}</small></div>`;
  }).join("");

  $("#metrics").innerHTML = [
    ["等待檢傷／候診", state.patients.filter(p => ["triage", "waiting", "called"].includes(p.status)).length],
    ["使用中診間", `${state.rooms.filter(r => r.patient_id).length} / 3`],
    ["進行中求助", urgent.length],
    ["可用床位", `${state.beds.filter(b => !b.patient_id).length} / 10`],
  ].map(([label, count]) => `<div class="metric">${label}<strong>${count}</strong></div>`).join("");

  $("#task-count").textContent = state.tasks.length;
  const tasks = [...state.tasks].sort((a, b) => (a.kind === "escort") - (b.kind === "escort") || a.id - b.id);
  $("#tasks").innerHTML = tasks.map(task => {
    const stage = displayStage(task);
    return `<article data-task="${task.id}" class="${task.kind !== "escort" ? "urgent" : ""}">
      <h3>${task.patient ? `${task.patient}｜` : ""}${kindName[task.kind]}</h3>
      <p>${locationName(task.location)}｜${task.nurse || "尚未指派"}</p>
      <div class="task-stage">${pill(stage, task.kind !== "escort" ? "alert" : "warn")}</div>
    </article>`;
  }).join("") || '<p class="muted">目前沒有進行中的任務。</p>';
  $("#events").innerHTML = state.events.map(event =>
    `<li><time>${new Date(event.time * 1000).toLocaleTimeString("zh-TW", { hour12: false })}</time>${escapeHtml(event.message)}</li>`
  ).join("") || '<li class="muted">目前沒有事件。</li>';
}

stream("dashboard", render).start();
