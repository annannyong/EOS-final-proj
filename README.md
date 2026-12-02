# ER Command 急診掛號與即時調度系統

三人嵌入式系統期末專題。病患掛號、檢傷、看診、急救求助與床位狀態由 C 排程核心管理。PC 提供網頁服務，手機和大螢幕透過瀏覽器接收即時更新。請使用虛構病歷進行展示。

![急診即時調度大螢幕，顯示模擬病患、急救室支援與任務監控](docs/er-command-dashboard.png)

## 架構

| 目錄 | 負責事項 |
| --- | --- |
| [rpi/](rpi/) | C、POSIX pthread、TCP socket、可選的 libgpiod |
| [server/](server/) | FastAPI、院內登入與操作權限、TCP 通訊、WebSocket 推播 |
| [web/](web/) | 繁體中文病患頁、醫護頁與 2D 急診平面圖 |
| [tests/](tests/) | 真實 C／HTTP／WebSocket 整合測試與 Chromium 展示驗收 |

C 核心用 `pthread_mutex_t` 保護事件佇列，並以 `pthread_cond_t` 喚醒排程執行緒。TCP 命令、GPIO 下降邊緣、模擬按鈴與每 250 毫秒的 timer 都會交給排程執行緒。病患、任務、診間與床位由同一個執行緒寫入，資源釋放與重新分派在同一次狀態更新完成。PC 每 250 毫秒左右讀取一次完整現況，再按使用者和頁面篩選後透過 WebSocket 推送。

```mermaid
flowchart LR
    Phone["病患／醫護手機"]
    Screen["2D Dashboard"]
    API["FastAPI｜院內登入與狀態投影"]
    TCP["C TCP socket 執行緒"]
    GPIO["RPi GPIO 按鈕執行緒"]
    Timer["250 ms 計時執行緒"]
    Queue["事件佇列｜pthread mutex / cond"]
    Core["C 排程執行緒｜檢傷、派工、急救與床位"]
    Sim["自動模擬時鐘｜Seed、到院、照護進度"]
    Phone <-->|HTTP / WebSocket| API
    Screen <-->|HTTP / WebSocket| API
    API <-->|TCP Socket| TCP
    TCP --> Queue
    GPIO --> Queue
    Timer --> Queue
    Queue --> Core
    Core <-->|同一執行緒| Sim
```

## 同一台 Linux PC 開發

需要 Git、C 編譯器、Make、Python 3.10 以上與 venv。Debian／Ubuntu 可先安裝相依套件。

```bash
sudo apt install git build-essential python3 python3-venv
git clone https://github.com/annannyong/EOS-final-proj.git
cd EOS-final-proj
make -C rpi
python3 -m venv .venv
.venv/bin/python -m pip install -r server/requirements.txt
```

在 repo 根目錄開兩個終端機，分別啟動以下程式。

```bash
# 終端機 1：C 核心
./rpi/er-core
```

```bash
# 終端機 2：PC 網頁服務
ER_DEMO=1 .venv/bin/python -m uvicorn server.app:app --host 0.0.0.0 --port 3000
```

| 裝置 | 網址 |
| --- | --- |
| PC 大螢幕 | `http://127.0.0.1:3000/dashboard` |
| 病患手機 | `http://<PC區網IP>:3000/patient` |
| 醫護手機 | `http://<PC區網IP>:3000/staff` |

用 `hostname -I` 查 PC 的區網 IP，例如 `192.168.1.20`。手機與 PC 需在同一個可互通的 Wi-Fi 或區網，PC 防火牆要允許 TCP 3000。展示模式的院內帳號為 `er`，密碼為 `er-demo`。登入後可以切換 N01～N05、D01～D03 和支援醫師 D04～D06。若用同一部電腦模擬多位病患，請使用個別瀏覽器設定檔，或分開使用一般與無痕視窗。

## RPi 與 PC 分開執行

在 RPi 上 clone 同一份 repo，安裝編譯相依套件。實體按鈴版支援 libgpiod 1.x 與 2.x。

```bash
sudo apt install git build-essential pkg-config libgpiod-dev gpiod
make -C rpi gpio
gpiodetect
gpioinfo
```

按鈕一端接 GND，另一端接選定的 3.3V GPIO 腳位。程式請求內部上拉、監聽下降邊緣，並用單調時鐘去彈跳。確認 `gpioinfo` 顯示的 chip 與 line offset，再設定下列範例值。BCM 編號、實體腳位編號與 chip line offset 的對照依板型及系統而定。執行帳號需要對相應 `/dev/gpiochip*` 有存取權。

在 PC 產生一次 `openssl rand -hex 32`，將同一組結果分別貼到 RPi 與 PC 的金鑰輸入提示。

```bash
# RPi 終端機
read -rsp 'TCP 共用金鑰: ' ER_CORE_KEY; echo
export ER_CORE_KEY
ER_BIND=0.0.0.0 ER_CORE_PORT=7100 ER_GPIO_CHIP=/dev/gpiochip0 \
  ER_GPIO_LINE=17 ER_GPIO_DEBOUNCE_MS=150 ./rpi/er-core-gpio
```

```bash
# PC 終端機。先完成上一節的 Python 安裝並換成 RPi 的實際位址。
read -rsp 'TCP 共用金鑰: ' ER_CORE_KEY; echo
export ER_CORE_KEY
ER_CORE_HOST=192.168.1.30 ER_CORE_PORT=7100 ER_DEMO=1 \
  .venv/bin/python -m uvicorn server.app:app --host 0.0.0.0 --port 3000
```

手機仍存取 PC 網址。請將 RPi 的 TCP 7100 限制為 PC 可連線，並在教室的可信區網使用。這版 TCP 及預設 HTTP 都是明文。沒有按鈕時可用 `make -C rpi` 產生的 `./rpi/er-core`，啟動時省略 `ER_GPIO_CHIP`，從醫護頁按「模擬候診區 A 按鈴」。

| 變數 | 預設值及作用 |
| --- | --- |
| `ER_BIND` | C 監聽位址，預設 `127.0.0.1` |
| `ER_CORE_HOST` | FastAPI 連線的 C 核心位址，預設 `127.0.0.1` |
| `ER_CORE_PORT` | C 和 FastAPI 使用的 TCP 埠，預設 `7100` |
| `ER_CORE_KEY` | 兩端相同的 32～128 字元十六進位金鑰。C 監聽區網時必填 |
| `ER_DEMO_WALK_SECONDS` | C 核心提供給 Dashboard 的步行秒數，預設 6，範圍 1～30。設定後重啟 C 核心 |
| `ER_ACK_TIMEOUT` | C 接單逾時秒數，預設 30。要做 10 秒停留展示時請保留預設 |
| `ER_GPIO_CHIP`、`ER_GPIO_LINE`、`ER_GPIO_DEBOUNCE_MS` | GPIO 晶片路徑、line offset（17）、去彈跳毫秒數（150）。未填晶片時停用 GPIO |
| `ER_DEMO` | 設為 1 可開啟自動模擬、載入展示場景、認領展示案件及模擬按鈴 |
| `ER_STAFF_USER`、`ER_STAFF_PASSWORD` | 院內帳密。正式關閉展示模式時必須設定密碼 |
| `ER_SESSION_KEY` | 固定長亂數可讓 PC 伺服器重啟後繼續識別既有瀏覽器 Cookie。預設每次啟動重新產生 |
| `ER_COOKIE_SECURE` | 經 HTTPS 反向代理部署時可設為 1，限制 Cookie 只經 HTTPS 傳送 |

## 展示操作

### 自動模擬與手機介入

1. 開啟 `/dashboard`，在「自動模擬」用院內帳號登入。按「開始」即建立預設 12 位虛構病患並開始到院。也可以先輸入 Seed、初始病患數（10～15）、到院間隔（2～120 個模擬秒）和速度（1～4 倍），再按「重設模擬場景」及「開始」。
2. 模擬病患使用 `S` 編號，按同一個 C 排程流程完成掛號、檢傷、叫號、診療、留觀或離院。相同 Seed 可重建初始病患的檢傷級別、留觀需求和到院順序。後續流程同時受手動事件及資源競爭影響。
3. 「暫停」凍結模擬時鐘與模擬人物的步行，手機、GPIO 及其接單逾時計時繼續運作。「套用間隔／速度」可在運作中調整設定。「重設模擬場景」清除模擬病患、任務和模擬統計，保留手機掛號、現場求助與人工統計，並停在暫停狀態。
4. 手機掛號使用 `P` 編號。手機求助和現場按鈴優先於模擬求助，N05 保留給人工任務。用手機接單或操作已指派的模擬任務後，該任務轉為人工處理。人工檢傷、開始或完成診療也會接管該位模擬病患的後續流程。
5. 大螢幕顯示 Ready Queue、已派任務、等床與等診間的案件。資源面板的使用率為當下快照。平均候診時間從掛號量到開始看診，緊急回應從求助量到護理師確認抵達。這些統計和時間軸使用實際秒數，並在載入下列手動展示場景時重置。

| 模擬事件 | 可在 Dashboard 觀察的結果 |
| --- | --- |
| 救護車抵達 | 標記救護車入口，病患經檢傷進急救室，D04 從支援待命區經走廊前往 |
| 同時求助與搶占 | 先安排帶位，再送出多筆緊急求助。可觀察未接單的帶位退回 Ready Queue、護理人力用盡與後續補派 |
| 接單逾時 | 一張模擬任務故意略過接單。到 `ER_ACK_TIMEOUT` 個模擬秒後，有空閒護理師時改派。4 倍速可縮短展示時間 |
| 床位壓力 | 增加模擬病患留觀需求並延長占床。可用 15 位初始病患及 4 倍速展示等床。醫護端釋出床位後，C Core 補派給最早可安排的等床病患 |

### 手動展示場景

在醫護端登入並展開「展示控制」。載入下列手動場景會重置 C Core 中的所有案件，適合在獨立展示時使用。

### P08 看診中求助與小護士動畫

1. 載入「P08 看診與求助」。大螢幕顯示 D02 在診療室 2 看診，N03 在護理站可派工。P06 在候診區 A 等待診療室 2。
2. 病患頁按「開啟 P08」，再按紅色「緊急求助」。診療室 2 高亮，N03 手機顯示「P08｜診療室 2｜緊急評估」。停 10 秒，N03 仍在護理站待接單。
3. N03 按「接單並出發」。大螢幕預設花 6 秒沿走廊走到診間門口，病患手機同步顯示護理師前往。到門口後停 10 秒，N03 繼續等待確認。行走中重新整理或 WebSocket 重連會依核心出發時間恢復位置。系統偏好減少動態效果時會直接顯示門口位置。
4. N03 按「已抵達」，小護士進入診間。動畫中提早按「已抵達」會立即同步為處理中，人物沿剩餘路徑進入診間。
5. N03 按「完成評估」，預設保留原檢傷級別。求助提示解除，小護士返回護理站，P08 繼續看診。

### 現場按鈴與同步完成診療

1. 接續 P08 場景，在醫護端按「模擬候診區 A 按鈴」，或按 RPi 實體按鈕。候診區 A 亮起，任務最初只有地點。
2. N03 接單並確認抵達，在「現場病患」選 P06，按「確認病患」。另一支手機可先從病患頁「開啟 P06」觀察同步。
3. N03 正在評估 P06 時，另一支醫護手機切換 D02，按 P08 的「完成看診」。診間釋出，N03 仍可繼續完成評估。P06 的當次求助結束後可收到診間叫號。

### P07 一般看診

1. 載入「P07 一般看診」。在病患手機輸入模擬症狀，選候診區 A 掛號。取得 P07 並開始等待檢傷。
2. 醫護頁切換 N01，從待檢傷名單挑選 P07，填入級別和需床選項。核心依級別與原始掛號先後派診。P07 收到「請至診療室 2」，診間保留給 P07。
3. 可在叫號後、開始看診前按求助。派工地點是病患仍所在的候診區 A，診間目的地仍為診療室 2。
4. 病患到診間後，D02 按「開始看診」。目前位置更新，等待時間定格。再選「離院」或「等待病床」並按「完成看診」。核心立即釋出診間、檢查下一位；若需床，有位即分配，滿床則在候診區 A 等候。醫護頁可釋出留床病患的床位。

### 搶占與接單逾時

1. 載入「搶占」。N03 有一張未接單的一般帶位，另外四位護理師正在處理任務。
2. 病患頁開啟 P07 並求助。大螢幕事件會顯示帶位退回隊列、緊急評估指派給 N03。已接單的任務繼續處理。若再有求助而無人可派，紅色案件留在隊列，護理師完成工作後依求助先後派工。
3. 要單獨展示逾時，可重啟 C 核心時加 `ER_ACK_TIMEOUT=5`，載入 P08 場景並求助。N03 略過接單時，核心會留下提醒並在有空閒人員時改派 N04。用舊指派送出的操作會被拒絕。兩支手機同選 N03 時，重複接單回傳現況，同一張任務只記錄一次接單。

## 自動測試

```bash
make -C rpi
.venv/bin/python -m unittest discover -s tests -v
```

整合測試會在獨立埠啟動 C 與 FastAPI，涵蓋既有手機流程、併發求助、重連、固定 Seed、人工接管與模擬並行、急救室支援、搶占、逾時和滿床補位。

可選的瀏覽器驗收需要先以展示模式啟動兩個程式，並讓 C 使用預設 30 秒接單逾時。請使用獨立展示資料，測試會載入並清除場景。

```bash
.venv/bin/python -m pip install playwright
.venv/bin/python -m playwright install chromium
.venv/bin/python tests/browser_demo.py
.venv/bin/python tests/browser_simulation.py
```

有系統 Chromium 時可設定 `ER_CHROMIUM=/usr/bin/chromium`。可用 `ER_TEST_URL` 指定測試網址，或用 `ER_SCREENSHOT` 指定截圖路徑。新版瀏覽器驗收會檢查人物位置與走廊軌跡、減少動態效果、重整及重連、D04 支援與模擬控制。

## 狀態定義與實體驗收

- 一般等待時間由核心計算，從掛號到醫師開始看診。緊急任務另記通報到接單、接單到抵達。
- 核心保留目前位置和叫號目的地。Dashboard 依 C Core 提供的事件時間與位置繪製人物。手機與 GPIO 任務的護理師走到門口後，等待醫護操作「已抵達」。
- PC 到 RPi 的連線中斷時，頁面顯示斷線，未取得 C 回覆的操作會提示尚未確認。恢復後以核心完整狀態重新同步。核心重啟會清除記憶體資料。
- 三間診間與急救室可同時診療。D04 負責急救室支援，D05、D06 與手術室顯示待命。觀察床有十張，床位依等候順序分派。
- 拿到實機後，請在 RPi 上重新編譯並確認 chip、line offset、GPIO 權限和接線。按一次鈴應只出現一張候診區 A 任務，快速連按時可觀察去彈跳；接著確認 PC 與兩支手機在區網上能完成接單、抵達、關聯與評估。
