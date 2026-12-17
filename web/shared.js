export const $ = (selector, root = document) => root.querySelector(selector);
export const $$ = (selector, root = document) => [...root.querySelectorAll(selector)];
export const locationName = (code) => /^W\d{2}$/.test(code) ? `臥床候診 ${code}` : /^CP\d{2}$/.test(code) ? `走廊暫放 ${code}` : ({
  AMB: "救護車入口", A: "候診區 A", R1: "診療室 1", R2: "診療室 2", R3: "診療室 3",
  ER: "急救室", OR: "手術室", ER01: "急救床 ER01", ER02: "急救床 ER02", OR01: "手術室 OR01",
  TR01: "檢傷站 TR01", TR02: "檢傷站 TR02", NS: "護理站", TRIAGE: "檢傷區", PARK: "推床停放區", SUP: "醫師待命區", ENTRY: "急診掛號入口"
})[code] || code || "—";
export const patientStatus = {
  triage: "等待檢傷", waiting: "候診中", called: "已叫號", consulting: "看診中",
  wait_bed: "等待床位", bed: "已入住", discharged: "已離院",
  triaging: "檢傷中", bed_reserved: "床位已預留", moving_bed: "移動中",
  wait_er: "等待急救床", er_reserved: "急救床已預留", moving_er: "轉送急救室", er_arrived: "已交接・等待急救",
  resuscitating: "急救中", wait_or: "等候手術", or_reserved: "手術室已預留", moving_or: "轉送手術室",
  or_arrived: "已交接・等待手術", surgery: "手術中", wait_recovery: "等待術後留觀", recovery: "術後留觀中",
  room_reserved: "診間已預留", moving_room: "轉送診間",
  bay_reserved: "臥床候診位已預留", moving_bay: "轉送臥床候診區",
  emergency_pending: "緊急求助等待中", emergency_assessing: "緊急評估中"
};
export const taskStatus = {
  held_transfer: "等候安全轉送", queued: "等待派工", assigned: "待接單", en_route: "前往中", arrived: "處理中", picked_up: "移動中", returning: "歸還推床", parking_cart: "安全停放空推床", suspended: "已暫停", resuming: "恢復中", done: "已完成"
};
export const taskWait = {
  safe_transfer: "原護理師隨車照護，等待安全交接",
  triage_arrival: "等待病患抵達檢傷站",
  assessment: "等待緊急評估完成",
  ambulance_bay: "等待臥床候診位",
  safety_parking: "護理師正在安全暫放空推床",
  rescue: "原任務暫停，等待緊急任務完成",
  transfer: "等待轉送或資源交接",
  triage_station: "等待可用檢傷站",
  trolley: "等待可用推床",
  bay: "等待臥床候診位",
  er_full: "急救床已滿",
  support: "等待現場照護安全交接",
  er_full_staff: "急救床已滿，等待護理人力到場支援",
  staff: "等待護理人力",
};
export const kindName = { aid: "緊急評估", site: "現場求助", escort: "一般帶位", triage: "檢傷", transport: "推床",
  support: "醫療支援", round: "留觀巡房", waiting_round: "臥床候診巡視", nursing_help: "一般護理求助" };
export const conditionStatus = { stable: "穩定", mild: "輕微異常", review: "需要醫師複診", critical: "危急" };
export const doctorDuty = {
  idle: "待命", follow_up_pending: "待接複診", moving_to_bed: "前往病床", follow_up_arrived: "已抵達病床",
  follow_up: "複診中", returning: "返回", call_paused: "暫停叫號",
};
export const careEvent = {
  demo_deterioration: "展示病情惡化",
  consultation: "一般診療", doctor_handoff: "更換主責醫師", observation_admitted: "留觀入住",
  postoperative_admitted: "術後留觀入住", round_started: "開始巡房", assessment_stable: "確認病況穩定",
  assessment_mild: "輕微異常照護", assessment_review: "需醫師評估", assessment_critical: "確認危急",
  follow_up_requested: "申請複診", follow_up_assigned: "指派主責醫師", follow_up_delegated: "指派代理醫師",
  follow_up_arrived: "醫師抵達病床", follow_up_started: "開始複診", follow_up_finished: "完成複診",
  follow_up_cancelled: "取消複診", consultation_suspended: "暫停診療", consultation_resumed: "恢復診療",
  follow_up_deferred: "優先支援急救或手術，複診重新派工",
  follow_up_ack_timeout: "複診接單逾時，重新派工",
  call_deferred: "延後叫號", rescue_support: "現場急救支援", rescue_handoff: "急救交接",
  repeat_rescue: "留觀再急救", resuscitation: "急救", surgery: "手術", reassessment: "穩定後重新評估",
  deterioration_reported: "已通報病況異常", doctor_notified: "已通知主責醫師",
  transport_delivered: "轉送交接", observation_extended: "延長留觀", discharge_review: "確認可出院",
  discharged: "出院",
};
export const urgentKind = kind => kind === "aid" || kind === "site";
export const transportPhase = {
  ambulance_triage: "救護車入口檢傷", fetch_cart: "前往取床", to_patient: "推空床接人", awaiting_pickup: "等待確認接人",
  to_bed: "推床移動中", awaiting_delivery: "床旁等待送達確認", returning: "歸還空床"
};
export const roleName = (role) => role.startsWith("N") ? "護理師" :
  Number(role.slice(1)) <= 3 ? "診療醫師" : role === "D06" ? "手術醫師" : "急救醫師";
export const pill = (text, tone = "") => `<span class="pill ${tone}">${escapeHtml(text)}</span>`;
export const escapeHtml = (value) => String(value ?? "").replace(/[&<>"']/g, (char) => ({
  "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"
})[char]);

let currentInstance;

export async function request(url, body) {
  const options = body === undefined ? {} : {
    method: "POST",
    headers: { "Content-Type": "application/json", ...(currentInstance ? { "X-ER-Instance": currentInstance } : {}) },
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

export function stream(view, onUpdate, getRole = () => "", onTransport = () => {}, developer = false) {
  let socket;
  let reconnect;
  let generation = 0;
  let latest;
  const query = () => `?role=${encodeURIComponent(getRole())}${developer ? "&developer=1" : ""}`;

  function consume(state) {
    if (state.instance && currentInstance) {
      const [server, epoch] = state.instance.split("-");
      const [lastServer, lastEpoch] = currentInstance.split("-");
      if (server === lastServer && Number(epoch) < Number(lastEpoch)) return;
    }
    if (state.online && latest?.online && latest.instance === state.instance &&
        (latest.revision > state.revision ||
         (latest.revision === state.revision && latest.clock_ms > state.clock_ms))) return;
    latest = state;
    if (state.instance) currentInstance = state.instance;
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

export const stretcherWait = { trolley: "等待空推床", bay: "等待臥床候診位", staff: "等待轉送護理師" };

// The Core issues a per-visit sequence for both walking and trolley calls.
export function createCalls() {
  const sound = document.createElement("button");
  sound.textContent = "啟用叫號聲";
  sound.className = "secondary sound";
  const text = document.createElement("output");
  text.className = "call-toast";
  text.hidden = true;
  text.setAttribute("aria-live", "polite");
  $(".top").append(sound);
  document.body.append(text);
  let context, timer;
  sound.onclick = async () => {
    try {
      context ??= new AudioContext();
      if (context.state === "running" && sound.getAttribute("aria-pressed") === "true") {
        await context.suspend();
        sound.textContent = "啟用叫號聲";
        sound.setAttribute("aria-pressed", "false");
      } else {
        await context.resume();
        sound.textContent = "關閉叫號聲";
        sound.setAttribute("aria-pressed", "true");
      }
    } catch { sound.textContent = "文字叫號"; }
  };
  const seen = new Set();
  return (state, people) => {
    const messages = [];
    for (const p of people) {
      if (!p.call_sequence || !p.called_room) continue;
      const key = `er-call-${document.body.dataset.view}-${state.instance}-${p.id}-${p.call_sequence}`;
      if (seen.has(key)) continue;
      seen.add(key);
      try {
        if (sessionStorage.getItem(key)) continue;
        sessionStorage.setItem(key, "1");
      } catch { /* In-memory deduplication still works. */ }
      if (["called", "moving_room", "room_reserved"].includes(p.status))
        messages.push(`${p.display_id} ${p.code}，叫號 · ${locationName(p.called_room)}`);
    }
    if (!messages.length) return;
    text.textContent = messages.join(" ／ ");
    text.hidden = false;
    clearTimeout(timer);
    timer = setTimeout(() => { text.hidden = true; }, 6500);
    if (context?.state !== "running") return;
    const tone = context.createOscillator(), volume = context.createGain();
    tone.frequency.value = 660;
    tone.connect(volume).connect(context.destination);
    volume.gain.setValueAtTime(.12, context.currentTime);
    volume.gain.exponentialRampToValueAtTime(.001, context.currentTime + .35);
    tone.start();
    tone.stop(context.currentTime + .4);
    if ("speechSynthesis" in window) {
      const speech = new SpeechSynthesisUtterance(text.textContent);
      speech.lang = "zh-TW";
      window.speechSynthesis.speak(speech);
    }
  };
}
