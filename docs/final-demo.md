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

## 正式展示操作

1. 登入 Dashboard，從「展示情境」下拉選單選擇項目。畫面會顯示 **Prepare**，達到初始條件就停在 **Ready**。例如選 2，Ready 時診間已開始看診，病患已完成檢傷並在候診。暖機走原本的醫療排程，背景隨機到院會等開始後才恢復。
2. 在 Ready 講解初始條件及黃框，再按「開始展示」。同一鍵在 **Running** 顯示「暫停」，在 **Paused** 顯示「繼續」。1× 適合講解，2× 或 4× 適合等待釋床或 Drain。全部情境仍可使用 Patient、Staff、GPIO 與正常急診流程。
3. **重新展示目前情境**會用選定 Seed 重建，保留目前資源、速率、Aging 等進階設定。切換或重新展示時，運行中或有手機掛號會出現確認視窗。確認後，本場病例和任務會清除。請使用虛構資料。
4. **System Reset** 會請你確認，清除含手機測試病例在內的本場資料與統計，恢復預設資源、15 秒 Aging、綠燈並停止蜂鳴器。登入、GPIO 和連線服務保持運作。手機會回到可重新掛號的畫面。
5. Seed、到院間隔、Aging、資源與留觀參數在「進階設定」。`/dashboard?developer=1` 可開啟舊測試控制。投影使用 `/dashboard`。必要時在「開放手機掛號」展開 QR Code。

| 操作 | 舊版 | 新版 |
| --- | --- | --- |
| 選擇情境 | 更換指引，另外按初始化 | 一次準備真實初始狀態，達成後停在 Ready |
| 啟停與重播 | 分開的啟停和多組重設 | 一顆開始／暫停／繼續按鈕，另一顆重播 |
| 清空本場 | 模擬重設保留手機病例 | 已確認的 System Reset 清空本場並重回預設，舊模擬 API 供開發使用 |
| Aging | 核心預設 60 秒，Aging 情境曾使用 5 秒 | 全院共用 15 秒，進階設定可調整 |

## 15 分鐘中文講稿

| 時間 | Ready 與操作 | 講稿及預期結果 |
| --- | --- | --- |
| 0:00–1:45 | **1 Normal Operation**。確認檢傷、候診、看診和留觀都已準備。開始後從 Patient 掛號 | 「這些病例由樹莓派上的 C Core 處理。GPIO、TCP 和 Software Timer 都把事件送進同一條序列化的佇列。現在我從手機掛號，投影會聚焦新病患。從 Staff 也可看到檢傷和叫號。」 |
| 1:45–3:10 | **2 Priority Scheduling**。看診間及一般候診表，開始後等第一間釋出，可用 2× | 「幾間診間正在看診，旁邊已有不同優先權的病患。等醫師完成，C Core 根據當下順位叫號。畫面高亮實際被叫到的人。」 |
| 3:10–4:40 | **3 Bounded Aging**。1× 開始，對照 Level 5 的列 | 「Level 5 等滿 15 秒升到 Priority 4，30 秒升到 Priority 3。實際檢傷等級仍是 5。Level 2 維持優先。同順位下先服務等得較久的人。Level 2 持續大量到院時，低順位仍可能久候。」 |
| 4:40–6:40 | **4 Emergency Preemption**。確認護理師皆忙，開始後用手機 SOS 或按 GPIO17 | 「按鈴會響約一秒。蜂鳴器由另一個執行緒控制，排程持續進行。核心挑可安全中斷的任務，保留原任務編號與進度。請看評估後原任務如何恢復。」 |
| 6:40–8:30 | **5 Ambulance Arrival & ER**。Ready 有接駁人力和車，開始後按 B | 「聽到兩個短音後請看救護車入口。護理師取空床，在入口交接和檢傷，再依等級送 ER 或臥床候診。到固定床交接後，空床會歸還。」 |
| 8:30–10:10 | **6 Resource Contention**。Ready 時看兩張 ER 床，再點緊急卡片的候床病患。開始後可用 2× | 「急救床已滿且還有危急病患，核心立即亮紅燈。這位病患已由護理師送到臥床候診，原推床仍跟著病患。一有急救床釋出，核心按急救順位派工轉送。等瓶頸解除，再依正常負載及遲滯規則恢復燈號。」 |
| 10:10–11:45 | **7 Observation & Deterioration**。看四床、主責醫師與巡房倒數。開始後用 D 或「觸發留觀異常」 | 「這四位病患都經過掛號、檢傷、診療和護理轉送。首輪巡房相隔五個模擬秒。N09 已抵達第一張床，其他護理師可支援。現在通報異常，請對照主責醫師通知和緊急評估，並觀察其餘各床持續巡房。護理師確認危急後才安排急救，實際接人後才釋出原床。」 |
| 11:45–13:00 | **8 Resource Load Indicator**。從綠燈開始，按「突發到院」，最後切 Drain／4× | 「燈號同步顯示護理、診間、急救、留觀、推床及候診壓力。遲滯讓一般負載短暫波動時燈色維持穩定。轉入紅燈時會響一次。」 |
| 13:00–14:00 | **9 Hardware Interaction**。Ready 後開始，依操作員提示操作實體鍵盤 | 「實體薄膜鍵盤經矩陣掃描及去彈跳，按鍵會進 C Core。請觀察出現的任務、護理師指派及實際反應時間。」 |
| 14:00–15:00 | 展開「開放手機掛號」，請兩支手機各自掛號及 SOS | 「手機、投影和實體裝置都連同一個 C Core。請掃描現場區網的 QR Code，核對兩位病患各自的編號及求助任務。」 |

### 操作員提示

Demo 7 可先在 1× 觀察第一輪，暫停核對四張床的倒數，再用 2× 繼續等候評估與轉送。若要另外展示主責或代理醫師複診，可使用開發工具中的「留觀病患需要複診」。若資源已調整，Ready 以啟用床數和畫面顯示的準備條件為準。

這段供彩排。第九項以實體鍵盤 `1` 揭露。硬體故障時，在已登入 Dashboard 以 PC `1` 備援。用 `3` 選目標、`5` 追蹤、`A` 觸發緊急評估，`7` 巡遊、`9` 隱藏角色。Monitor 保留派工、反應、搶占及恢復。完成第九項後可直接開手機掛號區。開發用虛擬控制器在 System Reset 後可透過登入的 `/dashboard?developer=1` 開啟。

## 展示備援與實機清單

- [ ] 使用獨立 LED 和蜂鳴器測試核對腳位、極性、音型、長響約一秒及退出後關閉。
- [ ] 用實體按鈕、手機及 Staff 模擬按鈴測長音。增加兩位不同病患 SOS，核對長音合併和各自派工。
- [ ] 用實體 B 觸發短音與入口接駁。用完推床時核對病患留在入口、危急現場支援與資源釋放後續派工。
- [ ] 核對 LED 高負載僅在進入 RED 響一次，重整與重連仍維持狀態。測切換倍速、暫停、System Reset 回綠／靜音及程序退出。
- [ ] 在 Demo 7 用實體 D 通報異常。核對醫師通知、評估後音效、急救轉送及其餘各床巡房。檢查 keypad IRQ、輪詢備援、長按及多鍵去彈跳。
- [ ] 測熱點與路由器故障切換，核對兩支手機的掛號、SOS、Staff 接單及 Dashboard 同步。

畫面停在 Prepare 時，先核對待準備理由和進階資源設定，再按重新展示。GPIO17 可用 Staff 模擬按鈴備援，4×4 可用 PC 鍵盤，LED 和蜂鳴器可用 PC mock。若兩台設備無法互通，可改 PC 單機及路由器方案。

**Physical GPIO Test: NOT RUN**。PC mock 與 libgpiod 編譯驗證屬軟體驗收。實際模組音量、接線、熱點與路由器仍按上表彩排。

## 軟體驗證

| 指令 | 驗證內容 |
| --- | --- |
| `.venv/bin/python -m pip install -r server/requirements.txt` | FastAPI 所需套件可安裝 |
| `make -B -C rpi`、`make -B -C rpi gpio` | C Core 與 libgpiod 1.x／2.x 版皆可編譯 |
| `ER_LED_MODE=mock ./rpi/er-core-gpio --led-test`、`ER_BUZZER_MODE=mock ./rpi/er-core-gpio --buzzer-test` | 模擬輸出依序顯示燈號，蜂鳴器長音、雙短音及關閉 |
| `.venv/bin/python -m unittest discover -s tests -v` | 97 項單元與整合測試通過，含分組執行與個別重跑。涵蓋九個 Ready、多床巡房、危急分流、推床交接、Aging、搶占與 Reset |
| `ER_CHROMIUM=/usr/bin/chromium .venv/bin/python tests/run_browser.py` | Chromium 16/16 通過，含分組執行與個別重跑。涵蓋投影護理面板、地圖聚焦、四床巡房、叫號、彩蛋、Reset 和 WebSocket 重連 |
| `.venv/bin/python exp/exp1/run.py --pilot --config exp/exp1/role-aware.json`、`.venv/bin/python exp/exp2/run.py --pilot --config exp/exp2/role-aware.json` | 兩組 pilot 及分析腳本通過，各產生 Low、High、Burst 三筆摘要。CSV 維持既有 41 欄格式 |

要重跑 GPIO 軟體驗證可使用已編譯的 Mock 模式。實體驗收按上方清單進行。
