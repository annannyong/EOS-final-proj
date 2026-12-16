# ER Command 期末 Demo

## 上課前

將 PC 和 Raspberry Pi 更新到同一個 Git 提交。先完成 Python 套件及 libgpiod 的安裝，再切到展示用 LAN。接線與腳位依實際板型核對。投影前，用一支觀眾手機走完掛號、SOS 與醫護評估流程。

### PC 與 Raspberry Pi 分開執行

在 RPi 與 PC 的專案目錄各執行一次 `git pull --ff-only`。如果使用功能分支，先把兩端都切到對應分支。兩端以 `ip -4 -br addr` 核對展示介面。事先以 `openssl rand -hex 32` 產生一次共用 TCP Key，分別填入兩端。

RPi 終端機

```bash
# 首次安裝
sudo apt install build-essential pkg-config libgpiod-dev gpiod
make -C rpi gpio
gpioinfo

read -rsp 'TCP Key: ' ER_CORE_KEY; echo
read -rp 'GPIO chip (例如 /dev/gpiochip0): ' ER_GPIO_CHIP
read -rp '緊急按鈴 line offset: ' ER_GPIO_LINE
read -rp '4×4 Row offsets（逗號分隔）: ' ER_KEYPAD_ROWS
read -rp '4×4 Column offsets（逗號分隔）: ' ER_KEYPAD_COLS
read -rp 'LED offsets（綠,黃,紅）: ' ER_LED_LINES
read -rp 'LED active low（0 或 1）: ' ER_LED_ACTIVE_LOW
export ER_CORE_KEY ER_GPIO_CHIP ER_GPIO_LINE ER_KEYPAD_ROWS ER_KEYPAD_COLS ER_LED_LINES ER_LED_ACTIVE_LOW
export ER_DEMO=1 ER_BIND=0.0.0.0 ER_CORE_PORT=7100 ER_KEYPAD_ENABLE=1
export ER_LED_CHIP="$ER_GPIO_CHIP" ER_LED_MODE=gpio
./rpi/er-core-gpio
```

PC 終端機

```bash
python3 -m venv .venv
.venv/bin/python -m pip install -r server/requirements.txt

read -rp 'RPi 區網 IP: ' ER_CORE_HOST
read -rp 'PC 區網 IP（手機可達）: ' ER_DEMO_PC_IP
read -rsp 'TCP Key: ' ER_CORE_KEY; echo
read -rsp '院內登入密碼: ' ER_STAFF_PASSWORD; echo
export ER_CORE_HOST ER_CORE_KEY ER_STAFF_PASSWORD
export ER_DEMO=1 ER_CORE_PORT=7100
export ER_PATIENT_URL="http://${ER_DEMO_PC_IP}:3000/patient"
.venv/bin/python -m uvicorn server.app:app --host 0.0.0.0 --port 3000
```

### PC 單機備援

以兩個終端機執行，並將 PC 終端機的 `ER_CORE_HOST` 改為 `127.0.0.1`。若已設定 TCP Key，兩個程序沿用同一值。使用 PC 鍵盤及 Staff 的模擬按鈴驗收。

```bash
make -C rpi
ER_DEMO=1 ER_BIND=127.0.0.1 ER_CORE_PORT=7100 ER_LED_MODE=mock ./rpi/er-core
```

### 連線方案與臨場切換

- **A．iPhone 13 熱點**。開啟「允許其他人加入」，讓 PC、RPi 與少數觀眾手機加入。先用 PC 測 RPi 的 7100，再用一支未登入的手機測 PC 的 `/patient`。若熱點裝置之間互相看不到，換方案 B。
- **B．獨立 Wi-Fi 路由器**。PC、RPi 使用網路線或 Wi-Fi，觀眾手機加入路由器的 Wi-Fi。關閉阻礙裝置互通的 AP Isolation。測試時可以拔掉 WAN，用區網驗證網頁、TCP、WebSocket 和 QR Code。
- PC 投影使用可被手機連入的區網 Dashboard 網址。VirtualBox 使用橋接客機 IP，或透過 NAT 轉送主機 TCP 3000 至客機 TCP 3000。NAT 轉送時 QR Code 填主機 IP。防火牆放行展示子網路存取 PC 3000，限制 RPi 7100 的來源為 PC。切換 LAN 後，重查兩端 IP，更新 FastAPI 的 `ER_CORE_HOST`、`ER_PATIENT_URL`，再從手機核對新 QR。 [README 區網部署](../README.md#區網部署與切換)

## 投影準備

投影先開 Dashboard。旁邊保留 Staff 分頁，登入後可依畫面切換 N01～N09 和 D01～D06。另用無痕視窗或不同瀏覽器設定檔開 Patient，避免重複使用同一病患 Session。展示時依需要切換投影分頁。Stage 5 請先準備一支可操作的 Patient 手機，Stage 9 請把焦點移至 Dashboard 平面圖空白處。

在 Dashboard 選好 Seed（例如 43），按「初始化／Reset Presentation」。每次選階段都會停在 Prepare。講完按「開始／繼續」，讓排程運行。上一階段或重新準備時，使用放在畫面上的現有案例與歷史時間軸。整場重來才按 Reset。設計中的 Bounded Aging 可能影響舊實驗與新版結果的比較，投影片請標示資料所用提交。

## 15 分鐘講稿

| 時間 | 階段與操作 | 口頭講稿與畫面 |
| --- | --- | --- |
| 0:00–1:15 | **1．系統初始化與架構介紹**。Reset 後在 Prepare 指向資源配置，按開始 | 「我們把急診動線放在同一張圖。RPi 的 C 程式管理人、床以及工作。GPIO、計時器與網路執行緒把事件送進同一條 pthread 佇列。PC 透過 TCP 讀取狀態，FastAPI 再用 WebSocket 把結果送給每支手機。」 |
| 1:15–2:45 | **2．病患掛號與檢傷**。切 Patient 掛號，再在 Staff 選空閒護理師手動開始檢傷。完成後回 Dashboard | 「掛號先排進待檢傷名單。護理師和病患都抵達檢傷站才開始計時。醫護填入檢傷 Level，核心按等級及資源可用性分流。手機會分開顯示所在位置與目的地。」 |
| 2:45–4:10 | **3．Priority Scheduling 與 Aging**。在 Prepare 先看四位示範病患的順位，再 Run 並在約第 10–12 模擬秒觀察，必要時暫停 | 「Level 5 每等滿五秒升一級，最後到 Priority 3。觀察它和 Level 3 同優先權時，等更久的病患會排前面。Level 2 仍先叫號。若 Level 2 持續湧入，低優先權仍可能飢餓。」 |
| 4:10–5:35 | **4．推床與資源分配**。Run 後可用 2× 等待指定病患的看診、預留與接送 | 「觀察目的床先被預留。護理師取空床，接到病患才釋出原診間。床旁完成交接後，推床還要回到停放區才可供下一張任務使用。切換階段時已有預留和轉送會一起帶過來。」 |
| 5:35–7:25 | **5．緊急求助與安全搶占**。Prepare 時按手機 SOS 或實體鈴，觀察暫停佇列。Run 看恢復，再觸發接單逾時並換 4× 等候 | 「已有帶位工作時，緊急評估可能搶占可安全中止的工作。病患正在推送時要等交接點。原任務保留 ID 和進度，評估結束後可恢復。接單逾時時，核心重新選護理師並使舊指派失效。」 |
| 7:25–9:15 | **6．急救與手術流程**。Run，追蹤第一位本階段危急病患。紅燈或 ER 等待出現時暫停 | 「這一批 Level 1 走急救佇列。兩張床有獨立預留，第三位需要等資源，同時可以在現場接受支援。急救醫師、護理師與病患都就緒才開始。第一位案例急救後會依既有流程排進手術室，再轉術後留觀。」 |
| 9:15–10:45 | **7．留觀與醫師複診**。選既有留觀病患，觀察巡房及主責。安排複診，等完成後再觸發再次急救 | 「入住後仍有定期巡房。病況需要複診時先考慮主責醫師。主責在正常診療中時，可以在畫面確認忙碌，再安排複診觀察代理醫師。確認危急的病患回到急救流程，保留原留觀床到安全接走。」 |
| 10:45–12:10 | **8．資源負載與 LED**。先等到綠燈，依序按黃色與紅色負載按鈕。縮短等候可切 4×，再讓隊列消化 | 「黃、紅事件在這裡建立新的到院病患。分數是即時護理師、診間、急救床、留觀床、推床和候診壓力的加權。急救滿載又有人等時立即亮紅。一般變色要持續一段時間，低回去也先等五秒。投影和 LED 讀的是同一個核心結果。」 |
| 12:10–13:40 | **9．硬體互動展示**。先展示未揭露的 Dashboard，Run 後用實體鍵盤按 `1`，再按 `3`、`5`、`A`、`7`。可按 `9` 留下監控 | 「接下來請看這個 4×4 矩陣鍵盤。事件先經去彈跳，再進 C Core。這是最後的彩蛋。追蹤靠近後，揮刀命中只會建立緊急評估任務。請看監控上的病患 ID、任務 ID 與被派到的護理師。等護理師評估後，核心才決定後續照護。」 |
| 13:40–15:00 | **10．開放觀眾手機掛號**。先確認投影 QR 網址，再開始。讓觀眾實際掛號和 SOS | 「請連上現場 Wi-Fi，掃描 QR Code 打開 Patient。醫護可以接收新的案件，再依排程處理。大家現在看到的手機、投影和硬體都接到同一個 C Core。」 |

## 展示備援

- 推床或急救資源尚未準備好時先 Run，利用倍速觀察既有任務完成，再回到要講的畫面。病患仍在途時，由醫護完成正常交接。
- 第 5 階段若有空閒護理師，SOS 會直接派工。先讓帶位進入待接單，再觸發或改展示逾時改派。GPIO 按鈴可由 Staff 的「模擬候診區 A 按鈴」代替。
- 第 7 階段尚無留觀病患時，執行準備好的留觀案例至入住。主責醫師可用 Staff 頁面暫持人工診療，再安排複診觀察代理。若已開啟真實醫護任務，留給醫護完成。
- 實體 4×4 失效時，先確認終端有 GPIO 成功初始化訊息。第 9 階段可在已登入的 Dashboard 改用 PC 數字列或數字鍵盤。方向鍵可移動、空白鍵暫停、加減鍵調整倍速。一般模式的虛擬控制器在「開發工具」。
- QR 指向本機或舊 IP 時，改用新區網的 `/patient` 完整網址，更新 `ER_PATIENT_URL` 後重啟 FastAPI。C Core 仍運作時，其狀態會在 WebSocket 重連後回來。

## Raspberry Pi 與現場驗收

- [ ] 用 `ER_LED_MODE=gpio ./rpi/er-core-gpio --led-test` 核對綠、黃、紅及關閉，並核對 LED active-low 和各腳位與鍵盤、按鈕無衝突。
- [ ] 測 iPhone 熱點和獨立路由器。在兩種 LAN 各確認 PC→RPi TCP、手機→PC HTTP 及 WebSocket。用兩支獨立手機同時掛號與求助。
- [ ] Stage 1～8 按實體 `1` 時畫面維持一般展示。第 9 階段進入時畫面維持未揭露，按 `1` 後兩個 Dashboard 同時顯示人物及事件監控。
- [ ] 核對 4×4 鍵位、邊緣或輪詢、方向鍵長按與放開、實體按鈴去彈跳。完成動作後比對監控來源 `RPi GPIO` 及真正的護理任務。
- [ ] Stage 8 核對 Dashboard 和實體 LED 的紅黃綠、急救滿載的立即紅燈，以及恢復時的遲滯。
- [ ] 暫停、改倍速、按 `9`、重整、WebSocket 重連後核對監控歷史。Reset 後再次確認畫面隱藏。
- [ ] 以觀眾手機實掃 Stage 10 QR，再核對 Staff 接單、抵達、完成評估和手機畫面同步。
