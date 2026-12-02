import { $, locationName, patientStatus, taskStatus } from "./shared.js";

// Every room connects to the main corridor through its marked door.
const hallY = 49;
const geometry = {
  A: { door: [12, 42], point: [12, 30] },
  R1: { door: [32, 42], point: [32, 34] },
  R2: { door: [50, 42], point: [50, 34] },
  R3: { door: [68, 42], point: [68, 34] },
  ER: { door: [88, 42], point: [88, 34] },
  NS: { door: [46, 56], point: [46, 76] },
  TRIAGE: { door: [30, 56], point: [30, 80] },
  SUP: { door: [88, 56], point: [83, 68] },
  OR: { door: [79, 87], turn: [78.5, 87], point: [88, 89] },
  ENTRY: { door: [13, 56], turn: [13, 72], point: [6, 84] },
  EXIT: { door: [13, 56], turn: [13, 72], point: [6, 94] },
  AMB: { door: [96, hallY], point: [96, hallY] },
};
const homes = [[41, 75], [46, 75], [51, 75], [43, 89], [49, 89]];
for (let i = 0; i < 10; i++) {
  const y = i < 5 ? 72 : 89;
  geometry[`B${String(i + 1).padStart(2, "0")}`] = {
    door: [66, 56], turn: [66, y], point: [58 + (i % 5) * 4.1, y],
  };
}

function inside(code, actor) {
  const index = Number(actor.id.slice(1)) - 1;
  if (code === "NS" && actor.type === "nurse") return homes[index];
  if (code === "SUP" && actor.type === "doctor") return [83 + (index - 3) * 5, 68];
  if (code === "A" && actor.type === "patient") {
    const seat = actor.seat ?? (index % 15);
    return [4.5 + (seat % 5) * 3.9, 26 + (Math.floor(seat / 5) % 3) * 5.5];
  }
  if (code === "TRIAGE" && actor.type === "patient")
    return [25 + (index % 5) * 2.4, 76 + (Math.floor(index / 5) % 3) * 6];
  if (code === "ENTRY" && actor.type === "patient")
    return [5 + (index % 4) * 2, 80 + (Math.floor(index / 4) % 2) * 7];
  const [x, y] = geometry[code].point;
  if (/^R[123]$|^ER$/.test(code))
    return [x + ({ nurse: -3.2, patient: 3.2, doctor: 0 }[actor.type]), actor.type === "doctor" ? y - 7 : y];
  if (code === "A" && actor.type === "nurse") return [12, 34];
  return [x, y];
}

function outward(code, actor, atDoor) {
  const room = geometry[code];
  const [x, y] = room.door;
  const corridor = [room.turn && code === "OR" ? room.turn[0] : x, hallY];
  if (atDoor) return [room.door, corridor];
  const points = [inside(code, actor)];
  if (room.turn && code !== "OR") points.push(room.turn);
  points.push([x, y]);
  if (code === "OR") points.push(room.turn);
  points.push(corridor);
  return points;
}

function route(actor, from, fromDoor, to, toDoor) {
  if (from === to) {
    if (fromDoor === toDoor) return [fromDoor ? geometry[from].door : inside(from, actor)];
    const path = outward(from, actor, false).slice(0, -1);
    return fromDoor ? path.reverse() : path;
  }
  return [...outward(from, actor, fromDoor), ...outward(to, actor, toDoor).reverse()];
}

function segments(points, ratio) {
  let distance = 0;
  return points.slice(1).flatMap((to, index) => {
    const from = points[index];
    const length = Math.hypot((to[0] - from[0]) * ratio, to[1] - from[1]);
    if (length < .001) return [];
    const previous = distance;
    distance += length;
    return [{ from, to, start: previous, end: distance, index }];
  });
}

function sample(points, ratio, progress) {
  const path = segments(points, ratio);
  if (!path.length) return { point: points[0], index: 0, direction: "south" };
  const distance = path.at(-1).end * Math.min(1, Math.max(0, progress));
  const part = path.find(segment => segment.end >= distance) ?? path.at(-1);
  const fraction = (distance - part.start) / (part.end - part.start);
  const [dx, dy] = part.to.map((value, i) => value - part.from[i]);
  const direction = Math.abs(dx * ratio) > Math.abs(dy) ? (dx < 0 ? "west" : "east") :
    (dy < 0 ? "north" : "south");
  return { point: [part.from[0] + dx * fraction, part.from[1] + dy * fraction],
    index: part.index, direction };
}

function remainingPath(points, ratio, progress) {
  const position = sample(points, ratio, progress);
  return [position.point, ...points.slice(position.index + 1)];
}

function nurseLabel(actor, stage) {
  const task = actor.task;
  const place = locationName(task?.location);
  const action = task?.kind === "escort" ? "帶位" : "評估";
  return {
    available: `${actor.id}｜護理站｜可派工`,
    assigned: `${actor.id}｜護理站｜待接單（${place}）`,
    en_route: `${actor.id} 前往${place}`,
    at_door: `${actor.id}｜等待醫護確認抵達`,
    arrived: task?.patient ? `${actor.id} 正在${action} ${task.patient}` : `${actor.id} 已抵達｜等待確認現場病患`,
    returning: `${actor.id} 返回護理站`,
  }[stage];
}

export function createFloor() {
  const actors = new Map();
  const floor = $("#floor");
  const reduceMotion = matchMedia("(prefers-reduced-motion: reduce)");
  const people = $("#people");
  let state;
  let received;
  let online = false;
  let frame;
  let ratio = 1;
  new ResizeObserver(() => {
    ratio = floor.clientWidth / (floor.clientHeight || 1);
    draw();
  }).observe(floor);
  reduceMotion.addEventListener("change", draw);

  function actorFor(id, type, simulated = false) {
    if (actors.has(id)) return actors.get(id);
    const element = document.createElement("div");
    element.className = `actor ${type}${simulated ? " simulated" : ""}`;
    element.dataset[type] = id;
    element.innerHTML = '<b></b><i><em></em></i>';
    element.firstChild.textContent = id;
    people.append(element);
    const actor = { id, type, element, label: element.firstChild };
    actors.set(id, actor);
    return actor;
  }

  function clock(time, simulated) {
    const elapsed = online ? Math.max(0, time - received) : 0;
    if (!simulated) return state.clock_ms + elapsed;
    return state.simulation.clock_ms + (state.simulation.running ? elapsed * state.simulation.speed : 0);
  }

  function timed(actor, motion, time, duration = state.walk_ms) {
    const waypoints = movement => route(actor, movement.from, movement.from_door, movement.to, movement.to_door);
    let approach = [];
    if (actor.type === "patient") {
      for (const step of actor.data.previous_movements) {
        approach = remainingPath([...approach, ...waypoints(step.movement)], ratio, step.elapsed / state.walk_ms);
      }
    }
    const points = [...approach, ...waypoints(motion)];
    const elapsed = clock(time, motion.simulated) - motion.at;
    const progress = reduceMotion.matches ? 1 : elapsed / duration;
    return { ...sample(points, ratio, progress),
      moving: progress >= 0 && progress < 1 && points.length > 1 && (!motion.simulated || state.simulation.running),
      finished: progress >= 1 };
  }

  function nurses(time) {
    for (const nurse of state.staff.filter(member => member.kind === "nurse")) {
      const actor = actorFor(nurse.id, "nurse");
      const task = actor.task;
      const home = inside("NS", actor);
      if (task?.status === "assigned") {
        paint(actor, { point: home }, "assigned", "待接單");
      } else if (task?.status === "en_route") {
        const pose = timed(actor, { from: "NS", to: task.location, to_door: true,
          at: task.route_at, simulated: task.route_simulated }, time);
        paint(actor, pose, pose.finished ? "at_door" : "en_route", pose.finished ? "門口等候" : "前往");
      } else if (task?.status === "arrived") {
        const elapsed = clock(time, task.arrival_simulated) - task.arrival_at;
        const progress = reduceMotion.matches || !task.arrival_at ? 1 : elapsed / 1000;
        const approach = route(actor, "NS", false, task.location, true);
        const insidePath = route(actor, task.location, true, task.location, false);
        const points = [...remainingPath(approach, ratio, task.route_elapsed / state.walk_ms), ...insidePath];
        paint(actor, { ...sample(points, ratio, progress), moving: progress < 1 && (!task.arrival_simulated || state.simulation.running) }, "arrived", "處理中");
      } else if (actor.finishedTask) {
        const last = actor.finishedTask;
        const pose = timed(actor, { from: last.location, to: "NS",
          at: last.return_at, simulated: last.return_simulated }, time);
        paint(actor, pose, pose.finished ? "available" : "returning", pose.finished ? "" : "返回");
      } else {
        paint(actor, { point: home }, "available");
      }
    }
  }

  function paint(actor, pose, stage, tag = "") {
    const { element } = actor;
    element.style.left = `${pose.point[0]}%`;
    element.style.top = `${pose.point[1]}%`;
    element.dataset.direction = pose.direction || "south";
    element.classList.toggle("walking", Boolean(pose.moving && online));
    if (element.dataset.stage !== stage || actor.tag !== tag) {
      actor.tag = tag;
      element.dataset.stage = stage;
      actor.label.textContent = tag ? `${actor.id} · ${tag}` : actor.id;
      if (actor.id === "N03") $("#nurse-status").textContent = nurseLabel(actor, stage);
      if (actor.type === "nurse" && actor.task?.status === "en_route") {
        const taskStage = $(`[data-task="${actor.task.id}"] .task-stage .pill`);
        const alertStage = $(`[data-alert="${actor.task.id}"] .alert-stage`);
        const label = stage === "at_door" ? "等待醫護確認抵達" : taskStatus.en_route;
        if (taskStage) taskStage.textContent = label;
        if (alertStage) alertStage.textContent = label;
      }
    }
    actor.moving = Boolean(pose.moving);
  }

  function draw(time = performance.now()) {
    cancelAnimationFrame(frame);
    if (!state) return;
    nurses(time);
    for (const actor of actors.values()) {
      if (actor.type === "nurse") continue;
      const { data } = actor;
      const movement = data.movement;
      const pose = movement ? timed(actor, movement, time) :
        { point: inside(actor.type === "doctor" ? actor.home : data.status === "triage" ? "TRIAGE" : data.location, actor),
          finished: true };
      actor.element.hidden = data.status === "discharged" && pose.finished;
      const stage = actor.type === "patient" ? data.status : data.status === "busy" ? "support" : "available";
      paint(actor, pose, stage, pose.moving ? (actor.type === "doctor" ? "支援" : patientStatus[stage]) : "");
    }
    if (online && [...actors.values()].some(actor => actor.moving))
      frame = requestAnimationFrame(draw);
  }

  function update(snapshot) {
    if (!snapshot.online) {
      if (online) {
        const time = performance.now();
        state = { ...state, clock_ms: clock(time, false),
          simulation: { ...state.simulation, clock_ms: clock(time, true) } };
      }
      online = false;
      draw();
      return;
    }
    state = snapshot;
    received = performance.now();
    online = true;
    const assigned = new Map(state.tasks.filter(task => task.nurse).map(task => [task.nurse, task]));
    for (const member of state.staff) {
      if (member.kind === "nurse") {
        const actor = actorFor(member.id, "nurse");
        actor.task = assigned.get(member.id);
        actor.finishedTask = state.history.find(task => task.nurse === member.id && task.finished_ms >= 0);
      } else {
        const actor = actorFor(member.id, "doctor");
        actor.data = member;
        actor.home = member.kind === "doctor" ? `R${Number(member.id.slice(1))}` : "SUP";
      }
    }
    const visible = new Set();
    for (const patient of state.patients) {
      const actor = actorFor(patient.code, "patient", patient.simulated);
      actor.data = patient;
      actor.seat = (patient.id - 1) % 15;
      visible.add(actor.id);
    }
    for (const [id, actor] of actors) {
      if (actor.type === "patient" && !visible.has(id)) {
        actor.element.remove();
        actors.delete(id);
      }
    }
    draw();
    const n03 = actors.get("N03");
    if (n03) {
      const status = $("#nurse-status");
      const label = nurseLabel(n03, n03.element.dataset.stage);
      if (status.textContent !== label) status.textContent = label;
    }
  }

  return { update, stage: id => actors.get(id)?.element.dataset.stage };
}
