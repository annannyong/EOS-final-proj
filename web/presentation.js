import { $, $$, escapeHtml, request } from "./shared.js";

const stages = [
  ["系統初始化與架構介紹", "觀察 5 位模擬病患、護理站與診間。介紹 C Core、pthread、TCP 與 WebSocket。"],
  ["病患掛號與檢傷", "投影 Patient 與 Staff。掛號後選擇護理師並負責檢傷，或開始模擬看兩個檢傷站分流。"],
  ["Priority Scheduling 與 Aging", "比較檢傷等級與 Effective Priority。5 秒提升一級。開始後約 13 個模擬秒釋放本階段的候診條件。"],
  ["推床與資源分配", "觀察床位預約、護理師取床、接走病患時釋出原診間、床旁交接與空車歸還。"],
  ["緊急求助與安全搶占", "暫停時用手機 SOS 或實體按鈴，再開始。觀察原任務 ID、進度、恢復與接單逾時改派。"],
  ["急救與手術流程", "觀察 Level 1、ER01／ER02 滿載與急救等待。第一位危急病患將在急救後進入手術流程。"],
  ["留觀與醫師複診", "觀察留觀床、巡房、主責／代理醫師。安排複診後等醫師完成，再觸發再次急救。"],
  ["資源負載與 LED", "記錄現有負載，依序增加到院。等待升級後繼續運行，觀察隊列消化與降級。"],
  ["硬體互動展示", "確認 GPIO 控制器連線，開始模擬後操作實體鍵盤。觀察硬體事件如何進入排程。"],
  ["開放觀眾手機掛號", "開始後請觀眾掃描 QR Code 掛號，並在 Patient 頁面測試 SOS。"],
];

export function createPresentation(refresh) {
  const panel = $("#presentation");
  const form = $("#presentation-controls");
  const incidents = $("#presentation-incidents");
  const registration = $("#presentation-registration");
  const feedback = $("#presentation-feedback");
  const select = form.elements.stage;
  let state;
  let pending = false;
  let lastScene;
  let patientOptions;
  let registrationLoaded = false;
  let monitor;
  select.add(new Option("選擇展示階段", "0", true, true));
  select.options[0].disabled = true;
  stages.forEach(([name], index) => select.add(new Option(`${index + 1}・${name}`, index + 1)));

  function status(message = "") {
    feedback.textContent = message;
    feedback.hidden = !message;
  }

  async function send(action, value = 0, event = "none") {
    if (pending || !state?.online || !state.authenticated) return;
    const { instance, scene, presentation } = state;
    pending = true;
    status();
    update(state);
    try {
      await request("/api/demo/presentation", {
        action, stage: presentation.stage, scene, instance, value, seed: Number(form.elements.presentation_seed.value), event,
      });
    } catch (error) {
      status(error.message);
    } finally {
      await refresh();
      pending = false;
      update(state);
    }
  }

  form.addEventListener("submit", event => {
    event.preventDefault();
    const action = event.submitter?.value;
    const stage = state?.presentation?.stage;
    event.submitter?.blur();
    if (action === "previous" || action === "next") send("prepare", stage + (action === "next" ? 1 : -1));
    else if (action) send(action, action === "prepare" ? stage : 0);
  });
  select.addEventListener("change", () => {
    const target = Number(select.value);
    select.blur();
    send("prepare", target);
  });
  form.elements.speed.addEventListener("change", () => {
    const speed = Number(form.elements.speed.value);
    form.elements.speed.blur();
    send("speed", speed);
  });
  incidents.addEventListener("submit", event => {
    event.preventDefault();
    const button = event.submitter;
    if (!button) return;
    button.blur();
    send("incident", Number(incidents.elements.patient.value), button.value);
  });

  async function showRegistration() {
    if (registrationLoaded) return;
    registrationLoaded = true;
    try {
      const { url } = await request("/api/demo/patient-url");
      const link = $("#presentation-patient-url");
      link.href = url;
      link.textContent = url;
      $("#presentation-qr-error").hidden = true;
    } catch (error) {
      registrationLoaded = false;
      $("#presentation-qr-error").textContent = error.message;
      $("#presentation-qr-error").hidden = false;
    }
  }

  function update(next) {
    state = next;
    const stage = state.presentation?.stage ?? 0;
    const running = state.simulation?.running;
    const authorized = state.online && state.authenticated && state.presentation;
    panel.hidden = !state.demo;
    $("#presentation-login").hidden = state.authenticated;
    form.hidden = !authorized;
    $("#presentation-details").hidden = !stage;
    $("#presentation-status").textContent = !state.online ? "離線" : !stage ? "尚未初始化" :
      running ? "Run・執行中" : "Prepare・已暫停";
    if (!state.online) return;
    if (lastScene !== state.scene) {
      lastScene = state.scene;
      form.elements.presentation_seed.value = stage ? state.simulation.seed : 42;
    }
    select.value = String(stage);
    form.elements.speed.value = state.simulation.speed;
    select.disabled = form.elements.speed.disabled = pending || !stage;
    for (const button of $$("button", form)) {
      button.disabled = pending || (button.value !== "reset" && (!stage ||
        (button.value === "run" && running) || (button.value === "pause" && !running) ||
        (button.value === "previous" && stage === 1) || (button.value === "next" && stage === stages.length)));
    }

    const watching = state.presentation?.cases ?? [];
    $("#presentation-focus").textContent = stage ? stages[stage - 1][1] : "";
    $("#presentation-cases").textContent = watching.length ? `觀察病患 ${watching.map(p => p.code).join("、")}` : "";
    const patients = state.patients.filter(p => ["bed", "recovery"].includes(p.status));
    const hint = stage === 4 && state.beds.filter(b => b.patient_id).length >= state.capacity.beds
      ? "目前留觀床全滿。請繼續運行並等待符合條件的病患出院。"
      : stage === 5 && !running && state.staff.some(p => p.kind === "nurse" && p.status === "available")
      ? "目前仍有空閒護理師，緊急任務可能直接派工。可先觀察護理工作占用再觸發求助。"
      : stage === 7 && !patients.length ? "目前沒有可複診的留觀病患。請繼續運行至床旁入住，或回第 4 階段查看轉送。"
      : "";
    $("#presentation-hint").textContent = hint;
    incidents.hidden = !authorized || ![5, 7, 8].includes(stage);
    $("#presentation-observation").hidden = stage !== 7;
    const optionsKey = patients.map(p => p.id).join(",");
    if (optionsKey !== patientOptions) {
      patientOptions = optionsKey;
      const patient = incidents.elements.patient;
      const current = patient.value;
      patient.replaceChildren(...patients.map(p => new Option(`${p.code}｜${p.location}`, p.id)));
      if (patients.some(p => String(p.id) === current)) patient.value = current;
    }
    for (const button of $$("button", incidents)) {
      button.hidden = Number(button.dataset.stage) !== stage;
      button.disabled = pending || (stage === 7 && !patients.length);
    }
    registration.hidden = stage !== 10;
    if (stage === 10) showRegistration();

    if (state.reaper_revealed && state.reaper_monitor) {
      if (!monitor) {
        monitor = document.createElement("section");
        monitor.className = "panel clinic-schedule";
        monitor.id = "reaper-monitor";
        monitor.setAttribute("aria-labelledby", "reaper-monitor-title");
        monitor.innerHTML = `<div class="panel-heading"><h2 id="reaper-monitor-title">Reaper Event Monitor</h2></div>
          <dl class="load-metrics"></dl><ol class="event-list"></ol>`;
        $(".activity").prepend(monitor);
      }
      const c = state.controller;
      const info = state.reaper_monitor;
      const mode = { manual: "手動", patrol: "巡遊", tracking: "追蹤" };
      const clock = seconds => new Date(seconds * 1000).toLocaleTimeString("zh-TW");
      const target = state.patients.find(p => p.id === c.target);
      const metrics = [
        ["首次召喚", clock(info.summoned_at)],
        ["控制模式", c.visible ? mode[c.mode] : "已隱藏"],
        ["追蹤目標", target ? `${target.code}（ID ${target.id}）` : "—"],
        ["揮刀／命中", `${c.attacks}／${c.hits}`],
        ["已觸發／已完成評估", `${c.deteriorations}／${c.completed}`],
        ["平均護理反應", c.responded ? `${(c.response_ms / c.responded / 1000).toFixed(1)} 秒` : "—"],
      ];
      $("dl", monitor).innerHTML = metrics.map(([label, value]) =>
        `<div><dt>${escapeHtml(label)}</dt><dd>${escapeHtml(value)}</dd></div>`).join("");
      $("ol", monitor).innerHTML = info.events.map(e => `<li><time>${clock(e.time)}</time>
        <span>${escapeHtml(e.message)}${e.patient_id ? ` · 病患 ID ${e.patient_id}` : ""}</span></li>`).join("");
    } else if (monitor) {
      monitor.remove();
      monitor = undefined;
    }
  }

  return { update };
}

export function renderResourceLoad(state) {
  const panel = $("#resource-load");
  if (!state.online) {
    if (!panel.hidden) $("#resource-load-status").textContent = "離線・顯示上次同步的負載";
    return;
  }
  const load = state.resource_load;
  panel.hidden = !load;
  if (!load) return;
  const percentage = fraction => `${(fraction * 100).toFixed(1)}%`;
  const score = $("#resource-load-score");
  score.textContent = `Load Score ${load.score.toFixed(1)}% · LED ${load.state}`;
  score.dataset.state = load.state;
  const names = { nurses: "護理師", rooms: "一般診間", er: "急救床", beds: "留觀床", trolleys: "推床" };
  $("#resource-load-metrics").innerHTML = Object.entries(load.resources).map(([key, item]) =>
    `<div><strong>${names[key]}</strong><span>${item.used}／${item.enabled} · ${percentage(item.utilization)}</span></div>`).join("");
  $("#resource-load-queue").textContent = `候診 ${load.queue} 人 · 最久 ${Math.floor(load.oldest_wait_ms / 1000)} 秒 · 壓力 ${load.queue_pressure.toFixed(1)}%`;
  const reasons = [];
  if (load.critical_waiting) reasons.push("急救資源不足，立即紅燈");
  if (load.score_state !== "GREEN") reasons.push(`綜合負載達 ${load.score_state} 門檻`);
  if (load.queue_state !== "GREEN") reasons.push(`候診人數達 ${load.queue_state} 門檻`);
  if (load.hysteresis_remaining_ms > 0)
    reasons.push(`候選 ${load.pending_state}，維持 ${Math.ceil(load.hysteresis_remaining_ms / 1000)} 秒後切換`);
  $("#resource-load-status").textContent = reasons.join(" · ") || "正常負載";
  const alert = $("#resource-load-alert");
  alert.hidden = !load.er_full;
  alert.textContent = load.critical_waiting ? `急救床滿載，${load.critical_waiting} 人等待急救床` : "急救床滿載";
}
