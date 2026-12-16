# ER Command 期末 Demo

## 展示前準備

在 PC 和 Raspberry Pi 使用同一版程式，課前先安裝 Python 套件和 libgpiod。以 `ip -4 -br addr` 查展示介面的 IPv4，在 PC 以 `nc -vz "$ER_CORE_HOST" 7100` 測試 Core 連線。以 `openssl rand -hex 32` 產生共用 TCP Key，分別輸入兩端。

### Raspberry Pi

用 `gpioinfo` 確認 chip 與 line offset。本表為樹莓派 40-pin 排針的 BCM 對照，須先符合實板接線。

| 裝置 | BCM GPIO | 實體 Pin |
| --- | --- | --- |
| Keypad Rows | 5、6、13、19 | 29、31、33、35 |
| Keypad Cols | 12、16、20、21 | 32、36、38、40 |
| 緊急按鈴 | 17 | 11 |
| 綠／黃／紅 LED | 22／23／24 | 15／16／18 |
| Active Buzzer 訊號 | 18 | 12 |

GPIO18 是控制訊號。先核對模組的供電、輸入電壓、工作電流及極性。適合 3.3 V 邏輯的模組可按規格接訊號。需要較高電流、電壓或驅動感性負載的蜂鳴器，使用合適的電晶體或 MOSFET 驅動、共地及所需保護元件。GPIO 腳位不可接入 5 V。這裡的長短音由 Active Buzzer 的開關時間產生。需要 PWM 的 Passive Buzzer 須另備驅動。

```bash
sudo apt install build-essential pkg-config libgpiod-dev gpiod
make -C rpi gpio
gpioinfo

read -rsp 'TCP Key: ' ER_CORE_KEY; echo
export ER_CORE_KEY
export ER_DEMO=1 ER_BIND=0.0.0.0 ER_CORE_PORT=7100
export ER_GPIO_CHIP=/dev/gpiochip0 ER_GPIO_LINE=17 ER_GPIO_DEBOUNCE_MS=150
export ER_KEYPAD_ENABLE=1 ER_KEYPAD_CHIP="$ER_GPIO_CHIP"
export ER_KEYPAD_ROWS=5,6,13,19 ER_KEYPAD_COLS=12,16,20,21
export ER_LED_MODE=gpio ER_LED_CHIP="$ER_GPIO_CHIP" ER_LED_LINES=22,23,24 ER_LED_ACTIVE_LOW=0
export ER_BUZZER_MODE=gpio ER_BUZZER_CHIP="$ER_GPIO_CHIP"
export ER_BUZZER_LINE=18 ER_BUZZER_ACTIVE_LOW=0 ER_BUZZER_DURATION_MS=1000
./rpi/er-core-gpio
```

先單獨執行 `./rpi/er-core-gpio --buzzer-test` 和 `./rpi/er-core-gpio --led-test` 核對極性與聲光。蜂鳴器測試會長響一次，再短響兩次。請先停止正在使用同一組 GPIO 的程序。未接蜂鳴器時設 `ER_BUZZER_MODE=off`。

### PC

```bash
python3 -m venv .venv
.venv/bin/python -m pip install -r server/requirements.txt

read -rp 'RPi 區網 IP: ' ER_CORE_HOST
read -rp '可由手機連到的 PC IP: ' ER_DEMO_PC_IP
read -rsp 'TCP Key: ' ER_CORE_KEY; echo
read -rsp '院內登入密碼: ' ER_STAFF_PASSWORD; echo
export ER_CORE_HOST ER_CORE_KEY ER_STAFF_PASSWORD
export ER_DEMO=1 ER_CORE_PORT=7100
export ER_PATIENT_URL="http://${ER_DEMO_PC_IP}:3000/patient"
.venv/bin/python -m uvicorn server.app:app --host 0.0.0.0 --port 3000
```

PC 單機備援時將 `ER_CORE_HOST` 改為 `127.0.0.1`。在另一個終端以 `make -C rpi` 編譯，執行 `ER_DEMO=1 ER_LED_MODE=mock ER_BUZZER_MODE=mock ./rpi/er-core`。兩端的 TCP Key 需一致。可用 `ER_BUZZER_MODE=mock ./rpi/er-core --buzzer-test` 單獨核對音型與時間。

### LAN 與投影

- **iPhone 13 熱點**。將 RPi、PC 與少數試用手機接入同一熱點。先用 PC 測 TCP 7100，再用手機測 `/patient`。
- **獨立 Wi-Fi 路由器**。PC 與 RPi 接 LAN 或 Wi-Fi。關閉阻擋展示裝置互通的 AP Isolation。優先使用已驗證的區網，即使沒有 WAN 也可展示。
- VirtualBox 可用橋接，或將主機 TCP 3000 NAT Forward 到客機 TCP 3000。QR Code 用手機可到達的 PC 或主機 IP。防火牆放行展示網段的 PC 3000，RPi 7100 僅放行 PC。
- 切換網路後更新 PC 和 RPi 位址、`ER_CORE_HOST` 與 `ER_PATIENT_URL`。重啟 FastAPI 後先用獨立手機掃描。投影 Dashboard，另外開 Staff 和不同 Session 的 Patient。 [README 區網部署](../README.md#區網部署與切換)

## Live Scenario 操作

1. 在 Dashboard 登入院內帳號。選情境只變更指引與外框，急診維持當前運作。可直接選擇，也可用上一個及下一個情境。
2. **初始化情境**使用已填的 Seed 準備該情境的模擬病例，停在 Prepare。按 **開始／繼續** 後觀察真實的 Ready 條件。要使用現有病患與資源，按 **沿用目前狀態**。
3. 換情境會保留現在的運行狀態、病患、資源與任務。用 **暫停** 停下模擬時鐘。背景到院預設每 10 個模擬秒一人，可調整間隔與 1×／2×／4×。關閉自動到院讓隊列消化。手動掛號、SOS 與硬體事件依原流程處理。
4. **重設目前情境**只重建該情境病例。**重設全部模擬**清除模擬病例和本場展示狀態，保留真實手機病例與仍有效的照護。若正在載人轉送或執行其他不可中斷的照護，等安全交接後再試。
5. **前往觀察位置**可捲到高亮區域。**聚焦案例**沿用 Case View。兩個 Dashboard 會從 C Core 同步目前情境、等待原因及實際病患與任務 ID。

## 15 分鐘中文講稿

| 時間 | 情境與操作 | 口頭講稿與畫面 |
| --- | --- | --- |
| 0:00–1:45 | **1 正常急診運作**。初始化並 Run。從 Patient 掛號，Staff 查看檢傷 | 「RPi 的 C Core 用 pthread 事件佇列序列化病患與資源。GPIO、計時器與 TCP 都從這裡進入。看護理師與病患一起前往檢傷站，再對照手機叫號。」 |
| 1:45–3:10 | **2 Priority Scheduling**。初始化，等三個診間實際使用，觀察第一間釋出 | 「每位候診病患都照同一套排程競爭。診間自然空出時，核心從合資格的佇列挑選下一位。手機和投影會同步叫號。」 |
| 3:10–4:40 | **3 Bounded Aging**。用 1×，盯著 Level 5 的等候時間和 Priority | 「診間忙碌時，Level 5 每五秒升一級，最多升到 Priority 3。原檢傷級別保留，Level 2 仍優先。同一順位等越久越前面。大量 Level 2 持續湧入仍可能使低優先權等很久。」 |
| 4:40–6:40 | **4 Emergency Preemption**。等護理師忙碌且核心顯示就緒，按 GPIO17 或手機 SOS | 「響鈴與派工是不同執行緒。護理師正在做可安全中斷的任務時，核心可暫停原工作。看原任務 ID、位置、進度與恢復。再安排一筆逾時，可看到 Lease 更新。」 |
| 6:40–8:30 | **5 Ambulance Arrival & ER**。Run 後按 B，觀察入口與 T 編號，可切 2× | 「救護車先到入口。護理師領空床、前往交接，在入口完成檢傷。Level 1 再轉至急救床。沒有推床時病患仍在救護車原有擔架上，急症可先獲現場支援。」 |
| 8:30–10:10 | **6 Resource Contention**。初始化急症批次，觀察 ER 滿載及候床 | 「有兩張 ER 床，其他急症先等候。資源占用與釋放都來自核心。等待時可做現場支援。同一個槽位、推床、護理師都不能重複分配。」 |
| 10:10–11:45 | **7 Observation & Deterioration**。留觀就緒後安排巡房、複診，或按 D | 「照護會持續到留觀。巡房和複診用既有派工，主責醫師忙碌時可安排代理。異常先評估，必要時才升級到急救或轉送。原床保留到安全接走。」 |
| 11:45–13:00 | **8 Resource Load Indicator**。增加到院或觸發突發，必要時切 Drain | 「分數來自護理、診間、急救、留觀、推床與候診壓力。一般變色有遲滯。急救全滿且有人要急救才走立即覆蓋。首次轉紅可聽到一聲，持續紅燈不重播。」 |
| 13:00–14:00 | **Hardware Interaction**。選第 9 項，依操作員流程示範實體鍵盤 | 「矩陣掃描和去彈跳完成後，按鍵成為正常 Core 事件。請對照投影中的任務與護理師反應時間。」 |
| 14:00–15:00 | 展開「開放手機掛號」，讓兩支手機獨立掛號、SOS | 「請連到現場 Wi-Fi，掃碼掛號。大家的手機、投影和實體裝置都接同一個 Core。請核對兩位病患各自的編號與求助任務。」 |

### 操作員提示

這段供彩排。第九項以實體鍵盤 `1` 揭露。硬體故障時，在已登入 Dashboard 以 PC `1` 備援。用 `3` 選目標、`5` 追蹤、`A` 觸發緊急評估，`7` 巡遊、`9` 隱藏角色。Monitor 保留派工、反應、搶占及恢復。完成第九項後可直接開手機掛號區。開發用虛擬控制器需在退出展示後登入 `/dashboard?developer=1`。

## 展示備援與實機清單

- [ ] 使用獨立 LED 和蜂鳴器測試核對腳位、極性、音型、長響約一秒及退出後關閉。
- [ ] 用實體按鈕、手機及 Staff 模擬按鈴測長音。增加兩位不同病患 SOS，核對長音合併和各自派工。
- [ ] 用實體 B 觸發短音與入口接駁。用完推床時核對病患留在入口、危急現場支援與資源釋放後續派工。
- [ ] 核對 LED 高負載僅在進入 RED 響一次，重整與重連仍維持狀態。測切換倍速、暫停、Reset 與程序退出。
- [ ] 驗證危急留觀評估和硬體事件的聲音、任務與轉送。檢查 keypad IRQ、輪詢備援、長按及多鍵去彈跳。
- [ ] 測熱點與路由器故障切換，核對兩支手機的掛號、SOS、Staff 接單及 Dashboard 同步。

現場條件未就緒時，可沿用目前狀態等候病患入住或資源釋放。GPIO17 可用 Staff 模擬按鈴備援，4×4 可用 PC 鍵盤，LED 和蜂鳴器可用 PC mock。若兩台設備無法互通，可改 PC 單機及路由器方案。

**Physical GPIO Test: NOT RUN**。PC mock 與 libgpiod 編譯驗證屬軟體驗收。實際模組音量、接線、熱點與路由器仍按上表彩排。
