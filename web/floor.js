import { $, locationName, patientStatus, taskStatus, transportPhase } from "./shared.js";

// Every room connects to the main corridor through its marked door.
const hallY = 49;
const geometry = {
  A: { door: [12, 42], point: [12, 30] },
  R1: { door: [32, 42], point: [32, 34] },
  R2: { door: [50, 42], point: [50, 34] },
  R3: { door: [68, 42], point: [68, 34] },
  ER: { door: [88, 42], point: [88, 34] },
  ER01: { door: [88, 42], turn: [88, 34], point: [83.5, 30] },
  ER02: { door: [88, 42], turn: [88, 34], point: [92.5, 30] },
  PARK: { door: [46, 56], turn: [46, 84], point: [46, 92] },
  NS: { door: [46, 56], point: [46, 76] },
  TRIAGE: { door: [30, 56], point: [30, 74] },
  TR01: { door: [30, 56], turn: [30, 66], point: [26.2, 76] },
  TR02: { door: [30, 56], turn: [30, 66], point: [34, 76] },
  SUP: { door: [30, 56], turn: [30, 83], point: [30, 90] },
  OR: { door: [79, 89], turn: [78.5, 89], point: [88, 90] },
  OR01: { door: [79, 89], turn: [78.5, 89], point: [88, 90] },
  ENTRY: { door: [13, 56], turn: [13, 72], point: [6, 84] },
  EXIT: { door: [13, 56], turn: [13, 72], point: [6, 94] },
  AMB: { door: [96, hallY], point: [96, hallY] },
};
const homes = [[41, 75], [46, 75], [51, 75], [43, 80], [49, 80], [40, 67], [52, 67], [42, 71], [50, 71]];
for (let i = 0; i < 10; i++) {
  const y = i < 5 ? 72 : 89;
  const suffix = String(i + 1).padStart(2, "0");
  geometry[`B${suffix}`] = { door: [66, 56], turn: [66, y], point: [58 + i % 5 * 4.1, y] };
  const bayY = i < 5 ? 66.5 : 76.5;
  geometry[`W${suffix}`] = { door: [88, 56], turn: [88, bayY], point: [81.2 + i % 5 * 3.6, bayY] };
}

const chairs = 20;
const isBay = code => /^W\d{2}$/.test(code);
const bedside = code => {
  const [x, y] = geometry[code].point;
  return [x, isBay(code) || code.startsWith("CP") ? y : y - 4];
};

function seatPoint(seat) {
  const overflow = seat - chairs;
  return overflow < 0 ? [4.5 + (seat % 5) * 3.9, 23 + Math.floor(seat / 5) * 5.1] :
    [4.5 + (overflow % 5) * 3.9, 60.5 + (Math.floor(overflow / 5) % 3) * 4.5 + Math.floor(overflow / 15) * .45];
}

function inside(code, actor) {
  if (code === "PARK") {
    const slot = (actor.cartSlot || 1) - 1;
    return [39.8 + (slot % 5) * 3, slot < 5 ? 88.5 : 95];
  }
  const index = Number(actor.id.slice(1)) - 1;
  if (code === "NS" && actor.type === "nurse") return homes[index];
  if (code === "SUP" && actor.type === "doctor") return [26.2 + (index - 3) * 3.8, 90];
  if (code === "A" && actor.type === "patient") return seatPoint(actor.seat ?? (index % chairs));
  if (code === "TRIAGE" && actor.type === "patient")
    return [25 + (index % 5) * 2.4, 67 + (Math.floor(index / 5) % 3) * 5];
  if (code === "ENTRY" && actor.type === "patient")
    return [5 + (index % 4) * 2, 80 + (Math.floor(index / 4) % 2) * 7];
  const [x, y] = geometry[code].point;
  if (isBay(code) && actor.type === "nurse") return [x, y - 3];
  if (/^B\d\d$/.test(code) && actor.type === "nurse") return [x + 1.4, y + 2];
  if (/^B\d\d$/.test(code) && actor.type === "doctor") return [x - 1.6, y - 3];
  if (/^R[123]$|^ER/.test(code) || code === "OR01")
    return [x + ({ nurse: -2.2, patient: 1.4, doctor: 0 }[actor.type]), actor.type === "doctor" ? y - 7 : y];
  if (code.startsWith("TR") && code !== "TRIAGE") return [x + (actor.type === "patient" ? 1.6 : -1.2), y];
  if (code === "A" && actor.type === "nurse") return [12, 34];
  return [x, y];
}

function outward(code, actor, atDoor) {
  const room = code === "A" && actor.type === "patient" && actor.seat >= chairs ?
    { door: [13, 56], turn: [13, 60] } : geometry[code];
  const [x, y] = room.door;
  const sideDoor = code === "OR" || code === "OR01";
  const corridor = [sideDoor ? room.turn[0] : x, hallY];
  if (atDoor) return sideDoor ? [room.door, room.turn, corridor] : [room.door, corridor];
  const points = [inside(code, actor)];
  if (room.turn && !sideDoor) points.push(room.turn);
  points.push([x, y]);
  if (sideDoor) points.push(room.turn);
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
  if (task?.kind === "triage") return `${actor.id}｜檢傷中｜${task.patient}`;
  if (task?.kind === "transport")
    return [actor.id, transportPhase[stage] || taskStatus[task.status], task.patient, task.destination].join("｜");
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
  const carts = new Map();
  const riding = new Set();
  const floor = $("#floor");
  const systemMotion = matchMedia("(prefers-reduced-motion: reduce)");
  const motionSelect = $("#motion-mode");
  let motionChoice;
  try { motionChoice = localStorage.getItem("er-dashboard-motion"); } catch { /* Storage may be unavailable. */ }
  if (!["full", "system", "reduced"].includes(motionChoice)) motionChoice = null;
  const motionMode = () => motionChoice ?? (state?.demo ? "full" : "system");
  const reduceMotion = () => motionMode() === "reduced" || (motionMode() === "system" && systemMotion.matches);
  const people = $("#people");
  const lines = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  lines.setAttribute("viewBox", "0 0 100 100");
  lines.setAttribute("preserveAspectRatio", "none");
  lines.setAttribute("class", "route-lines");
  floor.insertBefore(lines, people);
  const viewport = floor.parentElement;
  let selection = "";
  let related = new Set();
  let mode = "overview";
  let aim;
  let camera = { x: 0, y: 0, scale: 1 };
  const ambulance = $("#ambulance-bay");
  let state;
  let received;
  let online = false;
  let frame;
  for (const name of ["CP01", "CP02", "CP03"]) {
    const marker = document.createElement("span");
    marker.className = "corridor-bay";
    marker.dataset.corridorBay = name;
    marker.textContent = name;
    marker.title = `走廊空推床暫放點 ${name}`;
    floor.insertBefore(marker, people);
  }
  // The C Core uses this same normalized aspect ratio to locate patients during a demo hit.
  const ratio = 1.6;
  let featuredNurse = "N03";
  const reaper = document.createElement("div");
  reaper.className = "grim-reaper";
  reaper.dataset.caseActor = "死神";
  reaper.hidden = true;
  reaper.innerHTML = `
    <svg viewBox="0 0 82 72" aria-hidden="true">
      <g class="reaper-float">
        <path class="reaper-cape" d="M24 27 Q17 39 11 62 Q31 57 47 65 Q60 60 60 52 L50 26Z" fill="#191223" stroke="#9971ce" stroke-width="2"/>
        <path d="M16 35Q15 7 35 8Q55 9 56 36L47 46L25 45Z" fill="#171020" stroke="#ad7df0" stroke-width="2"/>
        <path d="M24 31Q24 19 36 19Q48 19 48 31Q48 38 43 40L43 44L31 44L31 40Q24 38 24 31" fill="#f7efff"/>
        <path d="M27 29Q31 25 34 30Q34 35 30 35Q26 35 27 29M39 30Q43 25 46 29Q47 35 43 35Q39 35 39 30M35 37L38 37L37 34Z" fill="#2d1843"/>
        <path d="M33 42V39M38 42V39" stroke="#8865a4" stroke-width="1.3"/>
        <g class="reaper-blade">
          <path d="M49 56L69 13" stroke="#a983df" stroke-width="3.5" stroke-linecap="round"/>
          <path d="M68 17Q64 7 53 6Q69 0 80 14L78 25Q74 16 68 17Z" fill="#e4d3ff" stroke="#9e64ef" stroke-width="1.6"/>
          <circle cx="54" cy="44" r="3.4" fill="#f7efff"/>
        </g>
        <path class="reaper-slash" d="M38 61Q70 60 78 27" fill="none" stroke="#d6a1ff" stroke-width="5" stroke-linecap="round"/>
      </g>
    </svg>`;
  for (let i = 0; i < chairs + 15; i++) {
    const seat = document.createElement("span");
    const [x, y] = seatPoint(i);
    seat.className = "waiting-seat";
    seat.style.left = `${x}%`;
    seat.style.top = `${y + 1.5}%`;
    floor.insertBefore(seat, people);
  }

  function updateMotionMode() {
    motionSelect.value = motionMode();
    floor.dataset.motion = reduceMotion() ? "reduced" : "full";
    draw();
  }

  motionSelect.addEventListener("change", () => {
    motionChoice = motionSelect.value;
    try { localStorage.setItem("er-dashboard-motion", motionChoice); } catch { /* Apply without persistence. */ }
    updateMotionMode();
  });
  systemMotion.addEventListener("change", updateMotionMode);
  document.addEventListener("visibilitychange", () => {
    if (!document.hidden) draw();
  });

  function actorFor(id, type, simulated = false) {
    if (actors.has(id)) return actors.get(id);
    const element = document.createElement("div");
    element.className = `actor ${type}${simulated ? " simulated" : ""}`;
    element.dataset[type] = id;
    element.dataset.caseActor = id;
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
    const progress = reduceMotion() || !duration ? 1 : elapsed / duration;
    return { path: progress < 1 ? points : null, ...sample(points, ratio, progress),
      moving: progress >= 0 && progress < 1 && points.length > 1 && (!motion.simulated || state.simulation.running),
      finished: progress >= 1 };
  }

  function cartFor(id) {
    if (!carts.has(id)) {
      const element = document.createElement("div");
      element.className = "trolley";
      element.dataset.trolley = id;
      element.innerHTML = '<b></b><div class="trolley-body"><i class="trolley-rider"></i></div>';
      people.append(element);
      carts.set(id, element);
    }
    return carts.get(id);
  }

  function cartPose(cart, pose, stage, patient) {
    cart.hidden = false;
    cart.style.left = `${pose.point[0]}%`;
    cart.style.top = `${pose.point[1]}%`;
    cart.dataset.stage = stage;
    cart.dataset.direction = pose.direction || "east";
    cart.classList.toggle("loaded", Boolean(patient));
    cart.dataset.pose = patient ? "lying" : "empty";
    if (patient) {
      cart.dataset.rider = patient;
      riding.add(patient);
    } else delete cart.dataset.rider;
    const rider = patient && actors.get(patient)?.data;
    cart.classList.toggle("critical", Boolean(rider?.emergency_state || rider?.needs_er));
    const label = [cart.dataset.trolley, patient || (stage === "parked_corridor" ? "暫放" : "")].filter(Boolean).join(" · ");
    if (cart.firstChild.textContent !== label) cart.firstChild.textContent = label;
  }

  function toRack(actor, origin, originSlot, slot) {
    const park = inside("PARK", { ...actor, cartSlot: slot });
    if (origin === "PARK") return [inside("PARK", { ...actor, cartSlot: originSlot }), park];
    if (origin === "NS") return [inside("NS", actor), [46, 84], park];
    return route({ ...actor, cartSlot: slot }, origin, false, "PARK", false);
  }

  function checkpointPath(actor, checkpoint) {
    const origin = { ...actor, cartSlot: checkpoint.origin_trolley };
    const to = checkpoint.transport ? "PARK" : checkpoint.to;
    const atDoor = !checkpoint.transport && !checkpoint.bedside;
    if (checkpoint.from_return) return fromReturn(origin, checkpoint.from, checkpoint.origin_elapsed, to, atDoor, checkpoint.trolley);
    return checkpoint.transport ? toRack(actor, checkpoint.from, checkpoint.origin_trolley, checkpoint.trolley) :
      route(origin, checkpoint.from, false, to, atDoor);
  }

  function fromReturn(actor, origin, elapsed, to, door, slot) {
    const previous = route(actor, origin, false, "NS", false);
    if (to === "NS" && !door) return remainingPath(previous, ratio, elapsed / state.walk_ms);
    return turnFromPath(actor, previous, elapsed, to, door, slot);
  }

  function redirectPath(actor, checkpoint, to, door, slot) {
    return turnFromPath(actor, checkpointPath(actor, checkpoint), checkpoint.elapsed_ms, to, door, slot);
  }

  function turnFromPath(actor, previous, elapsed, to, door, slot) {
    const pose = sample(previous, ratio, elapsed / state.walk_ms);
    const forward = previous.slice(pose.index + 1);
    const backward = previous.slice(0, pose.index + 1).reverse();
    if (Math.abs(pose.point[1] - hallY) < .01)
      return [pose.point, ...outward(to, { ...actor, cartSlot: slot }, door).reverse()];
    const forwardHall = forward.findIndex(([, y]) => y === hallY);
    const backwardHall = backward.findIndex(([, y]) => y === hallY);
    const choices = [forwardHall < 0 ? null : forward.slice(0, forwardHall + 1),
      backwardHall < 0 ? null : backward.slice(0, backwardHall + 1)].filter(Boolean);
    if (choices.length) {
      const distance = path => segments([pose.point, ...path], ratio).at(-1)?.end ?? 0;
      const access = choices.sort((a, b) => distance(a) - distance(b))[0];
      return [pose.point, ...access, ...outward(to, { ...actor, cartSlot: slot }, door).reverse()];
    }
    return [pose.point, ...backward, ...route({ ...actor, cartSlot: slot }, "NS", false, to, door)];
  }

  function nurseApproach(actor, task, to, door, cartSlot) {
    if (task.approach?.length) return task.approach.slice();
    const origin = { ...actor, cartSlot: task.origin_trolley };
    if (task.redirect) return redirectPath(origin, task.redirect, to, door, cartSlot);
    if (task.from_return) return fromReturn(origin, task.origin, task.origin_elapsed, to, door, cartSlot);
    if (to === "PARK") return toRack(origin, task.origin, task.origin_trolley, cartSlot);
    return route(origin, task.origin, false, to, door);
  }

  function transportRoutes(actor, task) {
    const cartSlot = Number(task.trolley.slice(1));
    const trolley = { ...actor, cartSlot };
    const patient = actors.get(task.patient) ?? { id: task.patient || "P01", type: "patient" };
    const rack = task.cart_origin || "PARK";
    const park = inside(rack, trolley);
    const approach = outward(rack, trolley, false);
    const pickup = task.loaded_path?.[0] ?? ((task.reuse_trolley || task.return_only) && task.location !== "AMB" ?
      bedside(task.location) : inside(task.location, patient));
    const patientPath = task.cart_approach ?? [...approach, ...outward(task.location, patient, false).reverse()];
    const start = outward(task.location, patient, false);
    start[0] = pickup;
    const loadedPath = task.loaded_path ?? [...start, ...outward(task.destination, patient, false).reverse().slice(0, -1), bedside(task.destination)];
    const fetchPath = nurseApproach(actor, task, rack, false, cartSlot);
    const meet = nurseApproach(actor, task, task.location, false, cartSlot);
    meet[meet.length - 1] = pickup;
    const returnPath = [bedside(task.destination), ...outward(task.destination, patient, false).slice(1),
      ...outward("PARK", trolley, false).reverse()];
    return { park, fetchPath, patientPath, loadedPath, returnPath, pickup, meet };
  }

  function timedPath(points, elapsed, paused = false, duration = state.walk_ms) {
    const progress = reduceMotion() || !duration ? 1 : elapsed / duration;
    return { path: progress < 1 ? points : null, ...sample(points, ratio, progress), moving: progress >= 0 && progress < 1 && !paused,
      finished: progress >= 1 };
  }

  function transportNurse(actor, time, idlePose) {
    const task = actor.task;
    const cart = cartFor(task.trolley);
    const { park, fetchPath, patientPath, loadedPath, returnPath, pickup, meet } = transportRoutes(actor, task);
    const stateClock = (at, simulated) => clock(time, simulated) - at;
    const paused = simulated => simulated && !state.simulation.running;
    const stageClock = stateClock(task.fetch_at, task.route_simulated);
    let pose;
    let phase = task.status;
    let pushing = true;
    const parked = task.reuse_trolley || task.return_only;
    const parkedStage = isBay(task.location) ? "occupied_waiting" : "occupied_consultation";
    function paintWaitingCart() {
      if (task.reuse_trolley) cartPose(cart, { point: pickup }, parkedStage, task.patient);
      else cartPose(cart, { point: parked ? pickup : park }, task.cart_origin ? "parked_corridor" : "reserved");
    }
    if (task.status === "parking_cart") {
      pose = timedPath(task.parking_path, stateClock(task.safe_at, task.parking_simulated),
        paused(task.parking_simulated), task.parking_ms);
      cartPose(cart, pose, "parking_cart");
    } else if (task.status === "assigned") {
      pose = idlePose;
      pushing = false;
      paintWaitingCart();
    } else if (parked && ["en_route", "resuming"].includes(task.status)) {
      pose = timedPath(meet, stateClock(task.route_at, task.route_simulated), paused(task.route_simulated), task.approach_ms);
      phase = pose.finished ? "awaiting_pickup" : "to_patient";
      pushing = false;
      paintWaitingCart();
    } else if (["en_route", "resuming"].includes(task.status) && stageClock < 0 && !reduceMotion()) {
      pose = timedPath(fetchPath, stateClock(task.route_at, task.route_simulated), paused(task.route_simulated), task.approach_ms);
      phase = "fetch_cart";
      pushing = false;
      cartPose(cart, { point: park }, task.cart_origin ? "parked_corridor" : "reserved");
    } else if (["en_route", "resuming"].includes(task.status)) {
      pose = timedPath(patientPath, stageClock, paused(task.route_simulated), task.empty_leg_ms);
      phase = pose.finished ? "awaiting_pickup" : "to_patient";
      cartPose(cart, pose, phase);
    } else if (task.reception && task.status === "arrived") {
      pose = { point: pickup };
      phase = "ambulance_triage";
      pushing = false;
      cartPose(cart, pose, "occupied_ambulance", task.patient);
    } else if (task.status === "picked_up") {
      pose = timedPath(loadedPath, stateClock(task.arrival_at, task.arrival_simulated), paused(task.arrival_simulated));
      phase = pose.finished ? "awaiting_delivery" : "to_bed";
      cartPose(cart, pose, phase, task.patient);
    } else {
      pose = timedPath(returnPath, stateClock(task.return_at, task.return_simulated), paused(task.return_simulated));
      cartPose(cart, pose, "returning");
    }
    const marker = {
      assigned: "待接單", fetch_cart: "取床", to_patient: "接人", awaiting_pickup: "等接人",
      ambulance_triage: "入口檢傷",
      to_bed: "推床", awaiting_delivery: "等送達", returning: "歸還", parking_cart: "安全暫放",
    }[phase];
    paint(actor, pose, phase, marker);
    actor.element.classList.toggle("pushing", pushing);
    const badge = $(`[data-task="${task.id}"] .task-stage .pill`);
    const status = transportPhase[phase] || taskStatus[phase];
    if (badge && badge.textContent !== status) badge.textContent = status;
  }

  function nurses(time) {
    for (const nurse of state.staff.filter(member => member.kind === "nurse")) {
      const actor = actorFor(nurse.id, "nurse");
      const task = actor.task;
      actor.element.hidden = nurse.status === "disabled";
      if (actor.element.hidden) continue;
      const idle = nurse.checkpoint_position ? { point: nurse.checkpoint_position } :
        nurse.checkpoint ? { point: sample(checkpointPath(actor, nurse.checkpoint), ratio, nurse.checkpoint.elapsed_ms / state.walk_ms).point } :
        nurse.return_movement ? timed({ ...actor, cartSlot: nurse.return_trolley }, nurse.return_movement, time) :
          { point: inside(nurse.location || "NS", actor), finished: true };
      if (task?.kind === "transport" && task.trolley) {
        transportNurse(actor, time, idle);
        continue;
      }
      const atDoor = task && !["round", "waiting_round", "triage", "support"].includes(task.kind);
      const approach = task ? nurseApproach(actor, task, task.location, atDoor) : null;
      actor.element.classList.remove("pushing");
      if (task?.handoff && task.status === "arrived") {
        paint(actor, { point: actors.get(task.patient)?.data.stop_position ?? inside(task.location, actor) }, "handoff", "現場急救支援");
      } else if (task?.kind === "triage") {
        const walking = ["en_route", "resuming"].includes(task.status);
        const pose = walking ? timedPath(approach, clock(time, task.route_simulated) - task.route_at,
          task.route_simulated && !state.simulation.running, task.approach_ms) : { point: inside(task.location, actor) };
        paint(actor, pose, walking ? "to_triage" : "triaging", walking ? "前往檢傷站" : "檢傷中");
      } else if (task?.status === "assigned") {
        paint(actor, idle, "assigned", "待接單");
      } else if (task && ["en_route", "resuming"].includes(task.status)) {
        const pose = timedPath(approach, clock(time, task.route_simulated) - task.route_at,
          task.route_simulated && !state.simulation.running, task.approach_ms);
        paint(actor, pose, pose.finished ? "at_door" : "en_route", pose.finished ? "等待確認抵達" : "前往");
      } else if (["round", "waiting_round", "support"].includes(task?.kind) && task.status === "arrived") {
        paint(actor, { point: actors.get(task.patient)?.data.stop_position ?? inside(task.location, actor) },
          "rounding", task.kind === "waiting_round" ? "候診巡視" : task.kind === "support" ? "處置支援" : "巡房");
      } else if (task?.status === "arrived") {
        const elapsed = clock(time, task.arrival_simulated) - task.arrival_at;
        const hasArrival = task.arrival_simulated || task.arrival_at !== 0;
        const progress = reduceMotion() || !hasArrival ? 1 : elapsed / 1000;
        const insidePath = route(actor, task.location, true, task.location, false);
        const points = [...remainingPath(approach, ratio, task.route_elapsed / task.approach_ms), ...insidePath];
        paint(actor, { ...sample(points, ratio, progress), moving: progress < 1 && (!task.arrival_simulated || state.simulation.running) }, "arrived", "處理中");
      } else {
        const returning = idle.finished === false;
        paint(actor, idle, returning ? "returning" : "available", returning ? "返回護理站" : "");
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
      if (actor.id === featuredNurse) $("#nurse-status").textContent = nurseLabel(actor, stage);
      if (actor.type === "nurse" && actor.task?.status === "en_route" && actor.task.kind !== "transport") {
        const taskStage = $(`[data-task="${actor.task.id}"] .task-stage .pill`);
        const alertStage = $(`[data-alert="${actor.task.id}"] .alert-stage`);
        const label = stage === "at_door" ? "等待醫護確認抵達" : taskStatus.en_route;
        if (taskStage) taskStage.textContent = label;
        if (alertStage) alertStage.textContent = label;
      }
    }
    actor.moving = Boolean(pose.moving);
    const path = (selection === actor.id || related.has(actor.id) || actor.element.classList.contains("tracked")) && pose.path;
    if (path && !element.hidden) {
      if (!actor.line) {
        actor.line = document.createElementNS(lines.namespaceURI, "polyline");
        lines.append(actor.line);
      }
      actor.line.setAttribute("points", path.join(" "));
    } else if (actor.line) {
      actor.line.remove();
      actor.line = null;
    }
  }

  function drawReaper(time) {
    const c = state.controller;
    const sim = state.simulation;
    floor.dataset.running = String(Boolean(online && sim.running));
    reaper.hidden = !c?.visible;
    if (!reaper.hidden && !reaper.isConnected) people.append(reaper);
    else if (reaper.hidden && reaper.isConnected) reaper.remove();
    const now = clock(time, true);
    if (reaper.hidden) return false;
    const fraction = c.move_ms ? Math.max(0, Math.min(1, (now - c.move_at) / c.move_ms)) : 1;
    const point = reduceMotion() ? c.to : c.from.map((coordinate, i) => coordinate + (c.to[i] - coordinate) * fraction);
    reaper.style.left = `${point[0]}%`;
    reaper.style.top = `${point[1]}%`;
    reaper.dataset.direction = c.direction;
    reaper.dataset.mode = c.mode;
    const swing = c.attack_event_id ? (now - c.attack_at) / c.attack_ms : 1;
    const animatingAttack = swing >= 0 && swing < 1;
    const pose = reduceMotion() ? 0 : animatingAttack ? -80 * Math.sin(swing * Math.PI) + 120 * Math.sin(swing * Math.PI / 2) : 0;
    reaper.style.setProperty("--swing", `${pose}deg`);
    reaper.style.setProperty("--slash", animatingAttack && swing > .35 ? String(Math.sin(swing * Math.PI)) : "0");
    reaper.dataset.attacking = String(animatingAttack);
    return sim.running && (fraction < 1 || animatingAttack || now < c.hit_until);
  }

  function casePosition(id) {
    const target = id === "死神" ? reaper : riding.has(id) ?
      [...carts.values()].find(cart => cart.dataset.rider === id && !cart.hidden) : actors.get(id)?.element;
    if (!target || target.hidden) return null;
    return [parseFloat(target.style.left), parseFloat(target.style.top)];
  }

  function drawCamera() {
    if (mode === "overview" && camera.scale === 1 && !floor.style.transform) return false;
    if (mode !== "overview" && (!aim || mode === "follow")) aim = casePosition(selection) || aim;
    const scale = aim ? 1.65 : 1;
    let x = 0, y = 0;
    if (aim) {
      const width = floor.offsetWidth, height = floor.offsetHeight, visibleWidth = viewport.clientWidth;
      x = Math.min(0, Math.max(visibleWidth - width * scale, visibleWidth / 2 - width * scale * aim[0] / 100));
      y = Math.min(0, Math.max(height * (1 - scale), height / 2 - height * scale * aim[1] / 100));
    }
    let changing = false;
    for (const [key, end] of Object.entries({ x, y, scale })) {
      if (reduceMotion() || Math.abs(camera[key] - end) < .01) camera[key] = end;
      else {
        camera[key] += (end - camera[key]) * .18;
        changing = true;
      }
    }
    floor.style.transform = changing || aim ?
      `translate(${camera.x}px, ${camera.y}px) scale(${camera.scale})` : "";
    return changing;
  }

  function setCase(person, links, view) {
    const viewChanged = selection !== person || mode !== view;
    if (!viewChanged && related.size === links.size && [...links].every(id => related.has(id))) return;
    if (viewChanged) {
      aim = null;
      if (view !== "overview") viewport.scrollLeft = 0;
    }
    selection = person;
    related = links;
    mode = view;
    viewport.classList.toggle("case-zoom", mode !== "overview");
    draw();
  }

  function mark(element, id, resource) {
    const relevant = related.has(id) || related.has(resource);
    element.classList.toggle("case-highlight", Boolean(selection && relevant));
    element.classList.toggle("case-dim", Boolean(selection && !relevant));
  }

  function draw(time = performance.now()) {
    cancelAnimationFrame(frame);
    if (!state) return;
    riding.clear();
    const arrivals = (state.ambulance_arrivals || []).filter(event => clock(time, true) - event.at_ms < 2000);
    const latestArrival = Math.max(-Infinity, ...arrivals.map(event => event.at_ms));
    const progress = Math.min(1, Math.max(0, (clock(time, true) - latestArrival) / 1600));
    const arriving = !reduceMotion() && progress < 1;
    ambulance.dataset.arriving = String(arriving);
    if (arriving) ambulance.style.setProperty("--arrival", (20 * (1 - progress)) + "px");
    const drawAgain = drawReaper(time) || (state.simulation.running && arriving);
    const hit = state.controller?.hit_until > clock(time, true) ? state.controller.hit_patient : 0;
    const selected = state.controller?.visible ? state.controller.target : 0;
    for (const cart of carts.values()) cart.hidden = true;
    for (const resource of state.trolleys) {
      if (resource.status === "disabled") continue;
      const cart = cartFor(resource.id);
      if (resource.status === "parked_corridor") {
        cartPose(cart, { point: geometry[resource.location].point }, "parked_corridor");
        cart.title = `${resource.id}・走廊暫放 ${resource.location}・原任務 #${resource.parking_task_id}`;
      } else if (resource.status === "available") {
        cartPose(cart, { point: inside("PARK", { cartSlot: Number(resource.id.slice(1)) }) }, "available");
      } else if (["occupied_waiting", "occupied_consultation"].includes(resource.status)) {
        const patient = state.patients.find(p => p.id === resource.patient_id);
        if (patient) cartPose(cart, { point: resource.location === "AMB" ? inside("AMB", actorFor(patient.code, "patient")) :
          bedside(resource.location) }, resource.status, patient.code);
      } else {
        const task = state.tasks.find(task => task.id === resource.task_id);
        if (task?.return_only && !task.nurse) cartPose(cart, { point: bedside(task.location) }, "reserved");
      }
    }
    nurses(time);
    for (const actor of actors.values()) {
      if (actor.type === "nurse") continue;
      const { data } = actor;
      const movement = data.movement;
      const patient = actor.type === "patient";
      actor.element.classList.toggle("reaper-hit", patient && data.id === hit);
      actor.element.classList.toggle("reaper-target", patient && data.id === selected);
      const pose = movement ? timed(actor, movement, time) :
        { point: data.stop_position ?? inside(data.location, actor),
          finished: true };
      if (patient) actor.element.dataset.pose = !pose.finished && !riding.has(actor.id) ? "standing" : data.posture;
      actor.element.hidden = data.status === "disabled" || (data.status === "discharged" && pose.finished) || riding.has(actor.id);
      actor.element.classList.toggle("critical", Boolean(data.needs_er || data.emergency_state));
      const waitingForBed = patient && ["wait_bed", "wait_recovery"].includes(data.status);
      const waitingForCart = patient && (data.waiting_for_stretcher === "trolley" || data.status === "bay_reserved");
      const stage = patient ? data.status : data.duty || "idle";
      const tag = waitingForBed ? "等留觀床" : waitingForCart ? "等推床" : actor.type === "doctor" ?
        stage === "follow_up" ? "複診" : pose.moving ? stage === "returning" ? "返回" :
          stage === "moving_to_bed" ? "前往複診" : "支援" : "" : pose.moving ? patientStatus[stage] : "";
      paint(actor, pose, stage, tag);
    }
    for (const cart of carts.values()) {
      const id = actors.get(cart.dataset.rider)?.data.id;
      cart.classList.toggle("reaper-hit", Boolean(id && id === hit));
      cart.classList.toggle("reaper-target", Boolean(id && id === selected));
    }
    for (const actor of actors.values()) mark(actor.element, actor.id);
    for (const cart of carts.values()) {
      cart.dataset.caseActor = cart.dataset.rider || "";
      mark(cart, cart.dataset.rider, cart.dataset.trolley);
    }
    mark(reaper, "死神");
    const movingCamera = drawCamera();
    if (movingCamera || (online && (drawAgain || [...actors.values()].some(actor => actor.moving))))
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
    if (state?.scene !== snapshot.scene) featuredNurse = "N03";
    featuredNurse = snapshot.tasks.find(task => task.nurse && ["aid", "site"].includes(task.kind))?.nurse ?? featuredNurse;
    state = snapshot;
    for (const bay of snapshot.corridor_bays) {
      const [x, y] = bay.point;
      geometry[bay.location] = { point: bay.point, door: [x, hallY] };
      const marker = $(`[data-corridor-bay="${bay.location}"]`);
      marker.style.left = `${x}%`;
      marker.style.top = `${y}%`;
    }
    received = performance.now();
    online = true;
    const assigned = new Map(state.tasks.filter(task => task.nurse).map(task => [task.nurse, task]));
    for (const member of state.staff) {
      if (member.kind === "nurse") {
        const actor = actorFor(member.id, "nurse");
        actor.task = assigned.get(member.id);
      } else {
        const actor = actorFor(member.id, "doctor");
        actor.data = member;
      }
    }
    const visible = new Set(state.staff.map(m => m.id));
    for (const patient of state.patients) {
      const actor = actorFor(patient.code, "patient", patient.simulated);
      actor.data = patient;
      actor.seat = patient.seat > 0 ? patient.seat - 1 : (patient.id - 1) % chairs;
      visible.add(actor.id);
    }
    for (const [id, actor] of actors) {
      if (!visible.has(id)) {
        actor.line?.remove();
        actor.element.remove();
        actors.delete(id);
      }
    }
    updateMotionMode();
    const featured = actors.get(featuredNurse);
    if (featured) {
      const status = $("#nurse-status");
      const label = nurseLabel(featured, featured.element.dataset.stage);
      if (status.textContent !== label) status.textContent = label;
    }
  }

  return { update, setCase, casePosition, stage: id => actors.get(id)?.element.dataset.stage,
    transportStage: id => actors.get(id)?.task?.kind === "transport" ? actors.get(id).element.dataset.stage : null };
}
