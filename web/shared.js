export const $ = (selector, root = document) => root.querySelector(selector);
export const $$ = (selector, root = document) => [...root.querySelectorAll(selector)];
export const locationName = (code) => ({
  A: "候診區 A", R1: "診療室 1", R2: "診療室 2", R3: "診療室 3",
  ER: "急救室", OR: "手術室", ER01: "急救床 ER01", ER02: "急救床 ER02", OR01: "手術室 OR01",
  TR01: "檢傷站 TR01", TR02: "檢傷站 TR02", NS: "護理站", TRIAGE: "檢傷區", PARK: "推床停放區"
})[code] || code || "—";
export const patientStatus = {
  triage: "等待檢傷", waiting: "候診中", called: "已叫號", consulting: "看診中",
  wait_bed: "等待床位", bed: "已入住", discharged: "已離院",
  triaging: "檢傷中", bed_reserved: "床位已預留", moving_bed: "移動中",
  wait_er: "等待急救床", er_reserved: "急救床已預留", moving_er: "轉送急救室", er_arrived: "已交接・等待急救",
  resuscitating: "急救中", wait_or: "等候手術", or_reserved: "手術室已預留", moving_or: "轉送手術室",
  or_arrived: "已交接・等待手術", surgery: "手術中", wait_recovery: "等待術後留觀", recovery: "術後留觀中",
  room_reserved: "診間已預留", moving_room: "轉送診間",
  emergency_pending: "緊急求助等待中", emergency_assessing: "緊急評估中"
};
export const taskStatus = {
  queued: "等待派工", assigned: "待接單", en_route: "前往中", arrived: "處理中", picked_up: "移動中", returning: "歸還推床", parking_cart: "安全停放空推床", suspended: "已暫停", resuming: "恢復中", done: "已完成"
};
export const kindName = { aid: "緊急評估", site: "現場求助", escort: "一般帶位", triage: "檢傷", transport: "推床", support: "醫療支援" };
export const urgentKind = kind => kind === "aid" || kind === "site";
export const transportPhase = {
  fetch_cart: "前往取床", to_patient: "推空床接人", awaiting_pickup: "等待確認接人",
  to_bed: "推床移動中", awaiting_delivery: "床旁等待送達確認", returning: "歸還空床"
};
export const roleName = (role) => role.startsWith("N") ? "護理師" :
  Number(role.slice(1)) <= 3 ? "診療醫師" : role === "D06" ? "手術醫師" : "急救醫師";
export const pill = (text, tone = "") => `<span class="pill ${tone}">${escapeHtml(text)}</span>`;
export const escapeHtml = (value) => String(value ?? "").replace(/[&<>"']/g, (char) => ({
  "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"
})[char]);

export async function request(url, body) {
  const options = body === undefined ? {} : {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(body),
  };
  let response;
  try {
    response = await fetch(url, { ...options, cache: "no-store", signal: AbortSignal.timeout(5500) });
  } catch {
    throw new Error("連線中斷，操作尚未確認。");
  }
  const payload = await response.json().catch(() => ({}));
  if (!response.ok)
    throw new Error(typeof payload.detail === "string" ? payload.detail : "無法執行操作，請檢查輸入。");
  return payload;
}

export function notice(message = "", error = false) {
  const element = $("#notice");
  element.textContent = message;
  element.hidden = !message;
  element.classList.toggle("error", error);
}

export function stream(view, onUpdate, getRole = () => "", onTransport = () => {}) {
  let socket;
  let reconnect;
  let generation = 0;
  let latest;
  const query = () => `?role=${encodeURIComponent(getRole())}`;

  function consume(state) {
    if (state.online && latest?.online && latest.instance === state.instance &&
        latest.revision > state.revision) return;
    latest = state;
    const indicator = $("#connection");
    indicator.className = `connection ${state.online ? "online" : "offline"}`;
    indicator.textContent = state.online ? "RPi 已連線" : "RPi 連線中斷";
    onUpdate(state);
  }

  async function refresh() {
    const version = generation;
    try {
      const state = await request(`/api/state/${view}${query()}`);
      if (version === generation) consume(state);
    } catch {
      if (version === generation) consume({ online: false, ...offlineMetadata() });
    }
  }

  function offlineMetadata() {
    return { demo: latest?.demo, authenticated: latest?.authenticated, roles: latest?.roles };
  }

  async function start() {
    const version = ++generation;
    clearTimeout(reconnect);
    onTransport("connecting");
    socket?.close();
    await refresh();
    if (version !== generation) return;
    const scheme = location.protocol === "https:" ? "wss" : "ws";
    socket = new WebSocket(`${scheme}://${location.host}/ws/${view}${query()}`);
    socket.onopen = () => {
      if (version === generation) onTransport("online");
    };
    socket.onmessage = ({ data }) => {
      if (version === generation) consume(JSON.parse(data));
    };
    socket.onclose = () => {
      if (version !== generation) return;
      onTransport("offline");
      consume({ online: false, ...offlineMetadata() });
      reconnect = setTimeout(start, 1200);
    };
  }
  return { start, refresh };
}
export const surgeryUrgency = { 1: "立即", 2: "緊急", 3: "可等候" };
