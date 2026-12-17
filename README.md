# ER Command 急診掛號與即時調度系統

三人嵌入式系統期末專題。病患掛號、檢傷、看診、急救求助與床位狀態由 C 排程核心管理。PC 提供網頁服務，手機和大螢幕透過瀏覽器接收即時更新。本專案用於嵌入式系統課程，請使用虛構病歷進行展示。


## 架構

| 目錄 | 負責事項 |
| --- | --- |
| [rpi/](rpi/) | C、POSIX pthread、TCP socket、可選的 libgpiod |
| [server/](server/) | FastAPI、院內登入與操作權限、TCP 通訊、WebSocket 推播 |
| [web/](web/) | 繁體中文病患頁、醫護頁與 2D 急診平面圖 |
| [tests/](tests/) | 真實 C／HTTP／WebSocket 整合測試與 Chromium 展示驗收 |

C 核心用 `pthread_mutex_t` 保護事件佇列，並以 `pthread_cond_t` 喚醒排程執行緒。TCP 命令、GPIO 下降邊緣、模擬按鈴與每 250 毫秒的 timer 都會交給排程執行緒。病患、任務與資源由同一個執行緒寫入，資源釋放與重新分派在同一次狀態更新完成。PC 每 250 毫秒左右讀取一次完整現況，再按使用者和頁面篩選後透過 WebSocket 推送。

```mermaid
flowchart LR
    Phone["病患／醫護手機"]
    Screen["2D Dashboard"]
    API["FastAPI｜院內登入與狀態投影"]
    TCP["C TCP socket 執行緒"]
    GPIO["RPi GPIO 按鈕執行緒"]
    Timer["250 ms 計時執行緒"]
    Queue["事件佇列｜pthread mutex / cond"]
    Core["C 排程執行緒｜派工、搶占、急救、手術及留觀"]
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

手機求助經 HTTP、FastAPI 和 TCP 送進 C 事件佇列。實體按鈴由 libgpiod 等待 GPIO 下降邊緣，去彈跳後送入同一佇列。FastAPI 核對院內登入及角色，C 核心驗證實際指派及合法狀態，網頁依 WebSocket 時間戳顯示位置與動作。

## 資源與排程

| 資源 | 預設 | 可配置範圍 |
| --- | --- | --- |
| 護理師 N01～N09 | 9 | 3～9 |
| 一般診間 R1～R3 與 D01～D03 | 3 組 | 1～3 組 |
| 急救床 ER01～ER02 與 D04～D05 | 2 組 | 1～2 組 |
| 手術室 OR01 與 D06 | 1 組 | 固定 |
| 檢傷站 TR01～TR02 | 2 | 1～2 |
| 留觀病床 B01～B10 | 10 | 4～10 |
| 移動推床 T01～T10 | 10 | 1～10 |
| 臥床候診 W01～W10 | 10 | 固定 |
| 自助報到區及護理站 | 各 1 | 固定 |

N01、N02 優先檢傷，N03～N05 優先一般任務，N09 優先巡房。緊急任務依 C 核心估算的抵達時間指派。全員共用派工佇列，每人同時只能有一項工作。Dashboard 登入後可套用配置，核心拒絕停用已預留或使用中的資源。一般診間從共用候診池叫號，預計診間可隨資源及順位變動，正式分配以 C 核心確認為準。

| 優先權 | 任務 |
| --- | --- |
| 0 | 已確認危急的救援、急救／手術支援與緊急轉送 |
| 1 | 尚待評估的緊急求助 |
| 2 | 高優先檢傷與逾時巡房 |
| 3 | 一般檢傷、推床、巡房與護理求助 |
| 4 | 一般帶位、臥床候診巡視及空床回收 |

同級護理任務通常按建立順序派工。兩項巡房同級時優先安排術後病患。手機、GPIO 和模擬事件使用相同危急程度規則。第 1 級進入急救流程，第 2 級可在評估時選擇是否需要急救，其餘進入一般診療。病患到院方式、檢傷級別、急救、手術、來源及自動管理分開記錄。

### 新版平面圖與檢傷叫號

主走廊上側是一般坐姿候診區、R1～R3 與 ER01／ER02。下側依序為急診掛號入口及加候區、TR01／TR02 與醫師待命區、護理站及推床停放區、B01～B10、W01～W10 與 OR01。醫師待命移到檢傷站後方、護理站旁，D04～D06 交接後仍沿走廊返回待命區。

| 區域 | 由左往右 |
| --- | --- |
| 走廊上側 | 一般坐姿候診 → R1 → R2 → R3 → ER01／ER02 |
| 主走廊 | 串連各區門口，右端有救護車入口 |
| 走廊下側 | 加候／掛號入口 → TR01／TR02 與醫師待命 → 護理站與 T01～T10 → B01～B10 → W01～W10 與 OR01 |

一般掛號病患先走到候診椅。主候診區共有 20 張椅子，額滿時後到病患前往入口旁的加候位置。待檢傷病患在候診區等候，只有 C Core 預留到檢傷站及護理師後，才會從目前位置出發。護理師同步從實際位置前往。病患和護理師抵達後才開始檢傷並開放「完成檢傷」。救護車病患留在入口等推床接駁並接受入口檢傷。完成交接與檢傷後，第 1 級走急救分流，其餘依結果進入急救或臥床候診。

| 檢傷完成後 | 流程 |
| --- | --- |
| 可坐姿等候 | 回到座位，依檢傷級別、候診時間及 Aging 排序，叫號後自行前往診間 |
| 需要臥床候診 | 依相同順位累積候診時間，等候推床與臥床候診位置。護理師取床、接人、送達後交回護理人力 |
| 急救 | 有床時直接預留 ER。滿床時，坐姿或位於檢傷區的危急病患依順位等待推床及護理師，資源足夠時優先轉往 W10、W09 等臥床候診位 |

「需要臥床候診」與「看診後可能需要留觀床」可分開勾選。W01～W10 接受仍需移動式推床的候診病患。ER01、ER02、OR01 與 B01～B10 都是固定床，送達並完成交接後才卸下移動式推床。急救和手術床會顯示可用、預留、已送達和處置中的狀態。

自動模擬在完成檢傷時才確認臥床候診需求。只需要留觀床的可步行病患照常入座及自行前往診間。病患留在原位等推床時，原檢傷站會保留到病患被接走。儀表板和手機會顯示推床、候診位或護理人力的等待原因。

初次檢傷、救護車入口檢傷、手機 SOS、實體按鈴、留觀巡房、醫師複診和展示事件，都走同一條危急分流。確認為 Level 1 或需要急救後，C Core 會移出一般候診佇列，停止自行步行，保留原推床並建立急救候床與轉送。若原本正在載人轉送，護理師先完成安全交接。急救滿床時，已在合適固定床的病患留在原床，缺少推床、候診位或轉送人力時留在原位置，並視人力安排現場支援。ER 釋床後，依急救隊列順序自動補位。若尚未接人，既有臥床候診轉送可改送 ER。

### 十台推床的占用與交接

```mermaid
flowchart LR
    Park["停放區可用"] --> Reserve["已預留"]
    Reserve --> Fetch["取空床 → 接人"]
    Fetch --> Moving["病患躺上推床並轉送"]
    Moving --> Bay["保留推床・臥床候診"]
    Moving --> Room["保留推床・診間"]
    Bay --> Reuse["護理師直接接手原車"]
    Room --> Reuse
    Reuse --> Moving
    Moving --> Fixed["交接固定急救、手術或留觀床"]
    Fixed --> Return["護理師歸還空車"]
    Room --> Leave["離院・空床回收任務"]
    Leave --> Return
    Return --> Park
```

護理師、移動式推床及候診位置各自記錄占用。推床停到 W01～W10 或診間時，原護理師即可接新任務，推床繼續綁定病患。送往下一站時，另一位護理師可以直接前往接手原推床。離開候診位置才釋出候診位。送抵固定床後，護理師把空車送回停放區後才恢復可用。病患直接由診間離院時，也會派發空車回收任務。

轉送的「已接到病患」及「確認送達」由 C 核心核對到站時間。急救與手術要等病患完成交接、醫師到場及支援護理師抵達。模擬暫停時可從醫師手機選「接管診療」，相關行程會從目前進度接續，以實際時間前往。護理師完成交接或完成空床歸還後即投入可派工人力，一邊步行回個人待命位置。返站途中接單會從當時的位置改道。

坐姿及臥床共用一般診療優先佇列。需要臥床而未取得推床、候診位或護理人力時，Dashboard 和病患手機會顯示等待原因。叫號前確認有護理師可轉送。危急轉送優先派工，已載人轉送先完成安全交接。臥床候診巡視使用低優先權，護理師巡視完即可接其他任務。

### 展示死神與候診分流

1. 留一間診療室使用中，從手機掛號兩位病患。第一位留在坐姿候診，第二位檢傷時勾選「需要臥床候診」。
2. 使用護理頁完成取床、接人、送抵 W01。確認護理師可再派工，W01 及原移動推床繼續顯示病患。
3. 開始模擬，按 `1` 召喚死神、`3` 切換目標、`5` 跟隨、`A` 揮刀。分別觀察坐姿、待檢傷與臥床病患的命中標記及緊急評估任務。
4. 在護理手機確認臥床病患危急後，觀察同一台推床轉送 ER。ER 滿床時可看到原推床仍占用、急救資源等待與現場支援。完成固定床交接後，空床沿原走廊回停放區。

### 三種候診佇列

| 佇列 | 資源 | C Core 排序順序 |
| --- | --- | --- |
| 一般診間 | R1～R3 | 動態優先權、本次候診較久者、病患 ID |
| 急救等待 | ER01～ER02 | 實際危急程度、進入急救等待佇列的先後 |
| 手術等待 | OR01 | 醫師評估的手術緊急程度、進入手術等待佇列的先後 |

**Bounded Aging** 僅套用於一般診間候診。Level 1 強制走急救流程。Level 2 與 Level 3 分別保持 Priority 2、3。Level 4 每滿一個間隔升至 Priority 3，Level 5 依序升至 Priority 4、3。預設間隔為 15 個模擬秒，可在 Dashboard「進階設定」設定 1～3,600 秒。Level 5 等滿 15 秒升至 Priority 4，30 秒升至 Priority 3。Priority 數字越低順位越前，同一 Priority 以本次等候較久者優先。實際檢傷 Level 及分流資格由醫護評估決定。急救與手術使用獨立隊列，等待急救且仍需要急救的病患由核心防止誤入一般診間。既有床邊評估、SOS 及巡房照常運作。

Aging 可縮短低優先權病患在 Level 3～5 之間的等待。若持續大量 Level 2 到院，低優先權病患仍可能發生 Starvation。各展示情境共用全院 Aging 設定，System Reset 恢復為 15 秒。Exp1／Exp2 Runner 明確使用設定檔的 `aging_interval`，缺省時採歷史實驗的 60 秒。

急救床滿載時，系統顯示警示並在有人力時派現場支援。床位可用後，依急救順位預留。若現場支援已開始，護理師完成後再接走病患。手術緊急程度由醫師在急救結果選「需要手術」時指定，依序為「立即」「緊急」「可等候」。自動模式會在急救處置後以固定 Seed 模擬醫師評估。正在進行的急救及手術會繼續占用資源，新的需求進入對應佇列。

### 候診與照護計時

- 一般候診在檢傷後入列才起算，叫號、預留一般診間或轉急救時結束。病患惡化時，已累積的一般候診保留，確認危急後從零計算急救資源等待。返回一般診療時開啟新一輪候診，Aging 從該輪重新計算。
- 急救與手術各自從入列計至資源預留。掛號、求助、確認危急、最近一段轉送的接人與交接、各階段首次處置都有獨立的單調時鐘時間戳。轉送耗時從接人算到交接。
- P／S 共用候診時鐘。尚未啟用自動模擬時以實際時間 1× 推進，模擬期間依倍速前進，暫停時凍結。人工操作仍可接管任務、確認病情或叫號。重新開始或重設自動場景會接續 P 病患既有候診時間。自動移動與處置使用模擬時鐘，人工接管後以真實時間接續。

### 安全搶占

- P0 為已確認危急、急救轉送與必要處置支援，P1 為尚待確認的 SOS、死神命中或現場求助。P2 為高危險檢傷與逾期巡房，P3 為一般檢傷、推床及護理，P4 為帶位、例行巡視與空床回收。同級主要依任務入列時間，巡房另保留逾期及術後排序。死神命中先派護理師評估，確認危急後才安排急救。
- 緊急派工先比較可用護理師的走廊路徑、當前座標與抵達時間。可用人力包含返站中的護理師。全員忙碌時，核心比較能安全中斷的任務及停床時間。已在急救、手術、載人轉送或安全交接的護理師會完成目前步驟。
- 推送空床時，可沿走廊停靠 CP01～CP03 的合法位置，抵達後釋出護理師。暫放點皆被占用時沿走廊歸還停放區。核心保留車號、占用和原任務，其他護理師可接續原任務。若 P0 需要推床，核心可重新分配已暫放的空床，原任務保留資源等待。病患原診間或固定床在病患被接走後釋出。
- 載人推床由原護理師繼續到安全交接點。若車上病患發生 SOS 或被死神命中，核心保留同一件緊急任務、病患當前座標及護理師。送達交接後優先派工評估。急救床滿載時仍會建立現場支援，Dashboard 顯示等待原因。
- C 核心保存原任務 ID、護理師、位置與路徑進度。搶占及重新指派時更新 lease。緊急任務結束後，以原 ID 重新派工。兩支手機重複操作時，C 核心核對指派版本和狀態。

Dashboard 側欄的「緊急事項」依核心急救順序列出危急病患，包含正在候床且尚未派工的人。每張病患卡彙整 Priority 0／1 任務、現場支援與轉送，顯示等待資源、護理師及推床。「一般事項」保留巡房、一般轉送、歸還及暫停／恢復中的原任務 ID。點選病患或護理師編號可聚焦地圖，完成的任務可在歷史紀錄查詢。

### 病患狀態機

```mermaid
flowchart TD
    In["自行到院／救護車到院"] --> Triage["等待檢傷 → 檢傷中"]
    Triage --> General["一般候診 → 叫號 → 診療"]
    General --> Exit["離院"]
    General --> Bed["候床 → 預留 → 轉送 → 留觀"]
    General --> Aid["求助等待 → 護理抵達 → 評估"]
    Bed --> Aid
    Triage --> Aid
    Triage --> ER["等待急救床 → 預留 → 轉送 → 交接 → 急救"]
    Aid -->|"確認需急救"| ER
    Aid -->|"評估完成後接續原流程"| General
    ER -->|"返回一般診療"| General
    ER -->|"需手術"| OR["等待手術 → 預留 → 轉送 → 交接 → 手術"]
    ER --> Bed
    ER --> Exit
    OR --> Recovery["等待術後床 → 預留 → 轉送 → 恢復"]
    Bed --> Rounds["定期巡房 → 評估病況"]
    Recovery --> Rounds
    Rounds -->|"需要醫師"| Review["主責／代理醫師到床複診"]
    Review -->|"繼續或延長留觀"| Rounds
    Rounds -->|"確認危急"| ER
    Review -->|"確認危急"| ER
    Rounds -->|"穩定且無待處理事項"| Clearance["出院評估"]
    Review --> Clearance
    Clearance --> Exit
```

求助與評估疊加在病患的照護階段上。固定床與手術資源依序顯示可用、已預留、已抵達和處置中。急救與手術各需一位對應醫師及一位支援護理師。沒有可用留觀病床時，術後病患留在 OR01 等候轉送。ER 滿床且仍有危急候床者時立即亮紅燈。個別病患的危急狀態與全院負載分開顯示，候床瓶頸解除後由原本的負載和遲滯規則決定燈色。

### 留觀、複診與急救交接

- 第 1 級病患由檢傷站直接進入急救等待。原檢傷護士持續在站支援，直到轉送護理師確認接人，才同時釋出護理師與檢傷站。
- 首次診療建立照護關係。一般診療、急救及手術後進入留觀，分別由當次診療、急救或手術醫師負責。再次危急時會通知原主責，並由急救團隊依資源安排優先接手。交接會保留首次診療、急救及手術醫師與照護紀錄。
- 一般及術後留觀由 C Core 建立實際占床計時。巡房會提早安排出發，護士抵達後才計算評估時長。N09 優先，忙碌時其他可用護理師可支援。逾期巡房提高派工優先權，緊急救援維持優先。
- 一般護理求助進入一般派工，SOS 進入緊急評估。評估可確認穩定、處理輕微異常、申請複診或確認危急。留觀危急會持續床邊支援，原床在實際接人後才釋放。
- 複診優先派主責醫師。等待 15 秒仍忙碌時嘗試派代理。人工複診指派如果超過 `ER_ACK_TIMEOUT` 仍未接單，原診間解除暫停，複診重新排隊，並更新指派版本。若無代理且主責的一般診療已達 5 秒安全點，可以暫停並保存剩餘進度。未開始的叫號可延後。急救或手術持續進行。醫師返回診間時優先恢復暫停的診療。
- 醫師複診完成後可繼續留觀、延長留觀或轉急救。「延長留觀」從原定結束時間加上一個巡房間隔。若原定時間已過，則從當下起算。出院須病況穩定、無待處理急救、複診或轉送。自動模式到達目標時間後會執行出院評估。人工模式由主責醫師確認，術後須先完成留觀入住。

| 留觀模擬參數 | 預設 |
| --- | --- |
| 巡房目標間隔 | 30 秒 |
| 巡房評估 | 3～5 秒 |
| 一般留觀 | 60～120 秒 |
| 術後留觀 | 90～180 秒 |
| 留觀評估異常率 | 8% |
| 急救後手術率 | 5% |

自動病患及任務使用模擬時鐘，暫停時連同行走停止。人工任務使用實際經過秒數，接管後從原進度接續。暫停期間由人員確認急救需求時，負責回到急救區的醫師會改用實際時間，從原路徑進度完成返程，其餘自動任務仍暫停。病況評估使用固定 Seed 及病患照護進度重現。可由 Dashboard 展開「留觀參數與展示情境」修改。模擬參數僅用於課程展示。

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
ER_DEMO=1 ./rpi/er-core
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

用 `hostname -I` 查 PC 的區網 IP，例如 `192.168.1.20`。手機與 PC 需在同一個可互通的 Wi-Fi 或區網，PC 防火牆要允許 TCP 3000。展示模式的院內帳號為 `er`，密碼為 `er-demo`。登入後可以切換 N01～N09、一般醫師 D01～D03、急救醫師 D04～D05 及手術醫師 D06。若用同一部電腦模擬多位病患，請使用個別瀏覽器設定檔，或分開使用一般與無痕視窗。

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
read -rp 'RPi 區網 IP: ' ER_CORE_HOST
ER_CORE_HOST="$ER_CORE_HOST" ER_CORE_PORT=7100 ER_DEMO=1 \
  .venv/bin/python -m uvicorn server.app:app --host 0.0.0.0 --port 3000
```

手機仍存取 PC 網址。請將 RPi 的 TCP 7100 限制為 PC 可連線，並在教室的可信區網使用。這版 TCP 及預設 HTTP 都是明文。沒有按鈕時可用 `make -C rpi` 產生的 `./rpi/er-core`，啟動時省略 `ER_GPIO_CHIP`，從醫護頁按「模擬候診區 A 按鈴」。

| 變數 | 預設值及作用 |
| --- | --- |
| `ER_BIND` | C 監聽位址，預設 `127.0.0.1` |
| `ER_CORE_HOST` | FastAPI 連線的 C 核心位址，預設 `127.0.0.1` |
| `ER_PATIENT_URL` | 選填的完整手機掛號網址，例如 `http://<PC區網IP>:3000/patient`。省略時依 Dashboard 連線來源產生 |
| `ER_CORE_PORT` | C 和 FastAPI 使用的 TCP 埠，預設 `7100` |
| `ER_CORE_KEY` | 兩端相同的 32～128 字元十六進位金鑰。C 監聽區網時必填 |
| `ER_DEMO_WALK_SECONDS` | C 核心提供給 Dashboard 的步行秒數，預設 6，範圍 1～30。設定後重啟 C 核心 |
| `ER_ACK_TIMEOUT` | 護理任務及人工複診接單逾時秒數，預設 30。要做 10 秒停留展示時請保留預設 |
| `ER_GPIO_CHIP`、`ER_GPIO_LINE`、`ER_GPIO_DEBOUNCE_MS` | GPIO 晶片路徑、line offset（17）、去彈跳毫秒數（150）。未填晶片時停用 GPIO |
| `ER_DEMO` | 設為 1 可開啟自動模擬、載入展示場景、認領展示案件及模擬按鈴 |
| `ER_STAFF_USER`、`ER_STAFF_PASSWORD` | 院內帳密。正式關閉展示模式時必須設定密碼 |
| `ER_SESSION_KEY` | 固定長亂數可讓 PC 伺服器重啟後繼續識別既有瀏覽器 Cookie。預設每次啟動重新產生 |
| `ER_COOKIE_SECURE` | 經 HTTPS 反向代理部署時可設為 1，限制 Cookie 只經 HTTPS 傳送 |

## PC／VirtualBox 控制器 Demo

在 Ubuntu 或 VirtualBox Ubuntu 的 Linux 終端機執行。PC 版不需要安裝 libgpiod。

```bash
sudo apt install git build-essential python3 python3-venv
git clone https://github.com/annannyong/EOS-final-proj.git
cd EOS-final-proj
git pull --ff-only
python3 -m venv .venv
.venv/bin/python -m pip install -r server/requirements.txt
make -C rpi
```

在專案根目錄分開開兩個終端機。

```bash
# 終端機 1
ER_DEMO=1 ./rpi/er-core

# 終端機 2
ER_DEMO=1 .venv/bin/python -m uvicorn server.app:app --host 0.0.0.0 --port 3000
```

開啟 `http://127.0.0.1:3000/dashboard?developer=1`，在期末展示面板以 `er`／`er-demo` 登入。在「進階設定」重設並開始舊版模擬，再展開「開發工具」。可以直接點選虛擬鍵盤，或勾選「開啟 PC 鍵盤控制」。輸入欄或表單有焦點時，先點平面圖空白處離開表單。解除勾選、失焦、分頁隱藏與斷線都會停止送出長按事件。

| 薄膜／虛擬按鍵 | 功能 | PC 按鍵 |
| --- | --- | --- |
| 1 | 召喚死神 | 1、Numpad1 |
| 2 | 向上移動 | 2、Numpad2、↑ |
| 3 | 切換合法目標 | 3、Numpad3 |
| A | 在範圍內揮刀 | A |
| 4 | 向左移動 | 4、Numpad4、← |
| 5 | 啟用或停止鎖定追蹤 | 5、Numpad5 |
| 6 | 向右移動 | 6、Numpad6、→ |
| B | 第 1 級病患乘救護車抵達 | B |
| 7 | 切換自動巡遊 | 7、Numpad7 |
| 8 | 向下移動 | 8、Numpad8、↓ |
| 9 | 隱藏死神 | 9、Numpad9 |
| C | 最多三位病患同時緊急求助 | C |
| * | 降低模擬倍速 | *、-、NumpadSubtract |
| 0 | 暫停或繼續模擬 | 0、Numpad0、空白鍵 |
| # | 提高模擬倍速 | #、+、NumpadAdd |
| D | 一位留觀病患突然惡化 | D |

字母不分大小寫。長按方向鍵會連續移動。其他按鍵每次按下只觸發一次。B、C、D 在模擬執行時可用，各自冷卻 2.4 個模擬秒。死神可穿牆，醫護、病患及推床繼續沿走廊移動。射程使用正規化地圖座標。冷卻預設為 5 個模擬秒，揮刀約 800 毫秒，從動畫開始到 60% 時再次驗證距離與病患狀態。畫面上的命中僅表示展示情境已觸發緊急評估。醫護確認危急後才進入正常急救流程。已在途的推床維持目前轉送，緊急評估等送達後在新位置派工。

平面圖下方的「動畫」可選「完整動畫」「跟隨系統」或「減少動畫」，選擇保存在此瀏覽器。Demo 預設完整，其他模式預設跟隨系統。如果 VirtualBox Ubuntu 的 Firefox 回報 `matchMedia("(prefers-reduced-motion: reduce)").matches === true`，直接將 Dashboard 設為「完整動畫」，可在保留作業系統偏好的同時播放人物步行、推床及揮刀。

## Raspberry Pi 4×4 GPIO 控制器 Demo

使用有 40-pin 接頭且提供 `/dev/gpiochip*` 的 Raspberry Pi、Raspberry Pi OS 或支援 GPIO character device 的 Linux。需準備單鍵操作的 4×4 薄膜鍵盤、八條訊號跳線，並保留原緊急按鈴的兩條線。

```bash
sudo apt install git build-essential pkg-config libgpiod-dev gpiod
git clone https://github.com/annannyong/EOS-final-proj.git
cd EOS-final-proj
git pull --ff-only
make -C rpi gpio
gpiodetect
gpioinfo
ls -l /dev/gpiochip*
```

依 `gpioinfo` 核對 chip 和 line offset。表內是預設 BCM 編號對應的實體腳位。不同板型的 chip 編號可能不同，請以實機輸出為準。執行帳號需對所用 GPIO 裝置有讀寫權限。若系統已透過 `gpio` 群組授權裝置，可使用 `sudo usermod -aG gpio "$USER"`，重新登入後確認 `id` 與裝置權限。

| 薄膜鍵盤訊號 | BCM GPIO | 40-pin 實體腳位 |
| --- | --- | --- |
| R1 | 5 | 29 |
| R2 | 6 | 31 |
| R3 | 13 | 33 |
| R4 | 19 | 35 |
| C1 | 12 | 32 |
| C2 | 16 | 36 |
| C3 | 20 | 38 |
| C4 | 21 | 40 |
| 既有緊急按鈴 | 17 | 11，另一端接 GND，例如 Pin 9 |

```text
RPi 40-pin 接頭（選列，奇數在左）     4×4 薄膜鍵盤
 Pin  9  GND     [● ●] Pin 10         GND 只供既有按鈴
 Pin 11  GPIO17  [● ●] Pin 12         GPIO17 ── 按鈕 ── GND
 Pin 29  GPIO5   [● ●] Pin 30         GPIO5  ── R1
 Pin 31  GPIO6   [● ●] Pin 32 GPIO12  GPIO6  ── R2   GPIO12 ── C1
 Pin 33  GPIO13  [● ●] Pin 34         GPIO13 ── R3
 Pin 35  GPIO19  [● ●] Pin 36 GPIO16  GPIO19 ── R4   GPIO16 ── C2
 Pin 37          [● ●] Pin 38 GPIO20                GPIO20 ── C3
 Pin 39          [● ●] Pin 40 GPIO21                GPIO21 ── C4
```

不同廠牌的八芯排線順序可能不同。依資料表或用萬用電表測量按鍵導通，辨識 R1～R4 與 C1～C4。上述薄膜鍵盤只有矩陣接點，各線接到對應的 GPIO。GPIO 訊號使用 3.3V 電位，接線表沒有 5V 腳位。先斷電接線。

| 新增核心設定 | 預設與用途 |
| --- | --- |
| `ER_DEMO` | 核心與 PC Server 都設為 `1`，啟用控制器；預設關閉 |
| `ER_KEYPAD_ENABLE` | `0`；設為 `1` 啟用 GPIO 薄膜鍵盤 |
| `ER_KEYPAD_CHIP` | 沿用 `ER_GPIO_CHIP`，未設定時使用 `/dev/gpiochip0` |
| `ER_KEYPAD_ROWS` | `5,6,13,19`，依 R1～R4 順序 |
| `ER_KEYPAD_COLS` | `12,16,20,21`，依 C1～C4 順序 |
| `ER_KEYPAD_DEBOUNCE_MS` | `30`，單調時鐘去彈跳 |
| `ER_KEYPAD_REPEAT_DELAY_MS` | `300`，方向鍵首次重複前的實際毫秒數 |
| `ER_KEYPAD_REPEAT_MS` | `100`，方向鍵重複間隔的實際毫秒數。核心限制每次重複至少間隔 75 毫秒 |
| `ER_KEYPAD_POLL` | `0`；若該 GPIO 驅動的邊緣事件不可用，可設為 `1` 使用輪詢 |
| `ER_KEYPAD_EXTERNAL_PULLUPS` | `0`，使用內建上拉。裝置不支援 bias 時，先在每個 C 線加外接 3.3V 上拉電阻，再設為 `1` |
| `ER_REAPER_COOLDOWN_MS` | `5000` 模擬毫秒，範圍 1000～60000 |
| `ER_REAPER_ATTACK_MS` | `800` 毫秒，範圍 600～1000。以出招時的倍速換算成模擬時間 |

在兩端使用同一組由 `openssl rand -hex 32` 產生的 TCP 金鑰。將 RPi 的 chip 路徑及 PC 指令中的 RPi 位址換成實機值。

```bash
# RPi
read -rsp 'TCP 共用金鑰: ' ER_CORE_KEY; echo
export ER_CORE_KEY
ER_DEMO=1 ER_BIND=0.0.0.0 ER_CORE_PORT=7100 \
  ER_GPIO_CHIP=/dev/gpiochip0 ER_GPIO_LINE=17 ER_GPIO_DEBOUNCE_MS=150 \
  ER_KEYPAD_ENABLE=1 ER_KEYPAD_CHIP=/dev/gpiochip0 \
  ER_KEYPAD_ROWS=5,6,13,19 ER_KEYPAD_COLS=12,16,20,21 ./rpi/er-core-gpio

# PC，先依前節安裝 Python 相依套件
read -rsp 'TCP 共用金鑰: ' ER_CORE_KEY; echo
export ER_CORE_KEY
read -rp 'RPi 區網 IP: ' ER_CORE_HOST
ER_DEMO=1 ER_CORE_HOST="$ER_CORE_HOST" ER_CORE_PORT=7100 \
  .venv/bin/python -m uvicorn server.app:app --host 0.0.0.0 --port 3000
```

手機與 PC 在同一區網，查 PC 的 `hostname -I`，用 `http://<PC區網IP>:3000/patient` 掛號，醫護用 `/staff` 接單。退出正式展示並開啟登入後的 `/dashboard?developer=1`。控制面板應顯示「GPIO 邊緣事件」或「GPIO 輪詢」。照上表逐鍵按下並放開，核對亮起的按鍵、來源 `RPi GPIO` 和對應結果。方向鍵另外驗證長按和鬆手。先為 D 準備留觀案件，再測 B、C、D，最後按既有 GPIO17 按鈴核對求助事件。若鍵位錯置，先檢查排線順序。若初始化失敗，檢查權限、chip、offset、重複線路及 GPIO17 衝突，再按需切換輪詢或使用外接上拉。初始化故障時 PC 與虛擬鍵盤仍可操作。GPIO character device 能確認線路已開啟，無法在閒置時判斷薄膜鍵盤是否已插入。

### 控制器與 EOS 技術

- 閒置時各 Row 拉低、Column 上拉。GPIO 下降沿由 Linux 核心提供給 libgpiod，使用者空間的 GPIO 執行緒以 `poll` 等待。這是 Linux GPIO edge event。輪詢備援每約 10 毫秒喚醒一次。掃描時其餘 Row 切為高阻抗，逐列拉低，穩定後取樣。去彈跳和長按由單調時鐘處理。偵測到多鍵時，等全部放開才接受後續按鍵。
- PC 或虛擬鍵盤經過 FastAPI 院內登入與 Demo 驗證，再透過 TCP Socket 送出。GPIO 執行緒將相同的 Key Event 放入 pthread 事件佇列。Mutex 與 condition variable 管理入列、喚醒及處理完成。C Core 排程執行緒單獨更新病患、死神及資源。Software Timer 依模擬時鐘處理追蹤、命中、冷卻及既有照護計時。
- 病情惡化由既有 Priority Scheduling 進行評估任務派工。安全搶占和 Resource Management 決定人力、推床及床位使用。FastAPI 透過 WebSocket 廣播 C Core Snapshot。前端以核心時間戳記和 `requestAnimationFrame` 插值，倍速與暫停由核心同步，瀏覽器重整後可從現有狀態接續。控制器統計只衡量課程展示的攻擊、惡化與緊急評估反應時間。

### 完整期末展示

1. 固定 Seed，開始自動模擬並用手機掛號。先觀察三種候診佇列、人力與推床分配。
2. 按 `1` 召喚，長按方向鍵穿過牆壁，按 `7` 看巡遊，再按方向鍵切回手動。
3. 按 `3` 選擇尚未進入急救流程的病患，按 `5` 自動跟隨。靠近後按 `A`，看揮刀、命中標記與護理派工。用護理手機接單並評估，確認危急後觀察急救轉送。
4. 按 `B` 叫救護車，按 `C` 讓多位病患同時求助。查看滿載、資源預留及安全搶占。
5. 等病患入住留觀床，按 `D` 觀察醫護通知及床旁評估。按 `0` 暫停檢視隊列，再按一次接續。按 `9` 隱藏死神。

## 期末展示模式

開啟 `/dashboard?presentation=1` 或按「展示視角」，右側切換八個投影視角，底部顯示對應的排程狀態與事件。兩區都可收合。點選人物、推床或床位查看詳情，以編號或暱稱搜尋角色。切換視角保留同一場模擬。回到「開發視角」可查看原有完整面板，進階操作仍使用 `/dashboard?developer=1`。

| 投影視角 | 搭配下方的情境 |
| --- | --- |
| 1 系統總覽 | 1 觀察自主到院、分工及連線 |
| 2 報到與候診 | 2、3 對照檢傷、Priority、Aging 與叫號 |
| 3 病床與推床 | 1、6 追蹤預留、取床、載人保護、交接與釋放 |
| 4 緊急搶占 | 4 觀察空推床暫停放及原任務恢復 |
| 5 急救與留觀 | 5、6、7 觀察接駁、急救、手術、巡房及複診 |
| 6 負載與燈號 | 8 觀察突發到院、資源使用率與恢復 |
| 7 實體控制 | 9 使用控制器，操作方式見上方鍵盤說明 |
| 8 多人互動 | 1 或沿用現場進度，投影掛號 QR Code，管理掛號與訪客接管 |

在 Dashboard 登入院內帳號，選擇情境即可準備。C Core 使用原本的排程建立檢傷、診療、轉送和留觀狀態。達到條件後停在 **Ready**，便於先講解。按同一個按鈕開始、暫停或繼續。倍速可選 1×／2×／4×，開始後預設每 10 個模擬秒新增一位背景病患。進階設定可調整 Seed、資源、到院、Aging 與留觀參數。

| 情境 | Ready 畫面與操作 |
| --- | --- |
| 1 Normal Operation | 一般診間、候診、留觀與待檢傷同時可見。開始後用手機掛號，投影會聚焦新病患 |
| 2 Priority Scheduling | 診間正在診療，候診至少有兩個不同優先權。開始後看哪位病患實際獲叫號 |
| 3 Bounded Aging | 診間忙碌且 Level 5 候診。用 1× 看 Priority 5 → 4 → 3，核對 Level 2 與同順位的排序 |
| 4 Emergency Preemption | 已啟用的護理師皆有工作，空推床正在歸還。先用 1×，開始後立即按鈴或送出手機 SOS，觀察 `RETURNING → PARKING_CART → SUSPENDED`。救援結束後追蹤原任務 ID 的恢復與歸還 |
| 5 Ambulance Arrival & ER | 有接駁護理師與推床。開始後用實體 B、PC B 或畫面按鈕，觀察入口交接與檢傷 |
| 6 Resource Contention | 預設兩張 ER 床正在使用，另有危急病患在臥床候診區占原推床。開始後看紅燈、現場支援，以及原車送往釋出的 ER 床 |
| 7 Observation & Deterioration | 預設四位病患透過正常照護流程入床。第一輪各相隔 5 個模擬秒，Ready 時已有人抵達床前執行巡房。開始後用實體或 PC 的 D 鍵，或用「觸發留觀異常」通報指定病患 |
| 8 Resource Load Indicator | 背景運作且燈號綠。用「突發到院」增加負載，或關閉自動到院觀察 4× Drain |
| 9 Hardware Interaction | 保持正常急診運作。實體鍵盤操作及備援方式見講稿 |

**重新展示目前情境**用選定的 Seed 重建場景，並保留目前倍速、資源與進階參數。切換或重新展示會換成獨立初始環境。系統運行中或已有手機掛號時，先確認才清除本場病例。這是課程模式，請使用虛構資料。

Demo 7 的留觀病患數取 4 人與啟用床數的較小值，留觀床可配置 1～10 張。初始這組病患至少有 300 個模擬秒的留觀期。暫停時倒數停止，恢復後依選定倍速推進。留觀表逐床顯示主責醫師、巡房倒數、最近一次巡房、任務與逾時。異常通報立即記錄主責醫師通知。護理師實際抵達完成評估後，核心才會依評估結果安排複診或急救。

**System Reset** 需以 `ER_DEMO=1` 啟動並由已登入醫護確認。它清空含手機測試病患在內的案件、任務、佇列、資源占用、事件和統計，恢復 9 位護理師、3 間診間、2 張急救床、1 間手術室、2 個檢傷站、10 張留觀床、10 張推床及預設參數。C Core 在 Scheduler Thread 執行重設，換用新的環境識別碼，使舊 Lease 與舊畫面操作失效。TCP、FastAPI、WebSocket、GPIO 及登入 Session 保持運作。LED 回到綠燈，蜂鳴器取消舊提示。

「開放手機掛號」可取得使用 `ER_PATIENT_URL` 的 QR Code。過往 A～H、模擬 API 和虛擬鍵盤可供測試與開發，院內操作員從 `/dashboard?developer=1` 的進階設定操作。 [15 分鐘中文講稿與實機驗收](docs/final-demo.md)

- 病患在 `/patient` 用虛構資料掛號，暱稱可留空，重名時以病患編號區分。由「我的角色／就醫進度／病歷／通知」追蹤位置、SOS、叫號及離院結算。焦慮、不適和診斷為模擬資訊。按「啟用叫號聲」開啟提示音和瀏覽器支援的語音，畫面同步顯示文字。
- 在 `/staff` 選現有護理師，使用「我的角色／任務中心／通知／紀錄」。Auto 由核心派工及執行，Assisted 接受中央派工後逐步確認，Manual 可在任務中心選擇核心列出的病患、工作及可用檢傷站。一般工作在有空閒 Manual 護理師時提供 5 個模擬秒的優先領單時間。緊急事件仍由核心派工。正式展示的醫師由核心自動處置，手機只供觀察。
- 切換模式保留原任務及資源。離開頁面會嘗試交回 Auto，失聯 15 秒後由核心收回控制權。視角 8 的院內操作員可暫停新掛號，既有病患仍可求助。訪客接管預設關閉，開啟後由區網 `/staff` 加入，關閉時收回訪客控制權。

### 救護車入口接駁

背景到院、展示按鈕與 PC／GPIO B 鍵共用 C Core 的入口流程。病患先在 Ambulance Bay 用原有擔架等待。核心派護理師取空床、到入口確認交接並檢傷。入口檢傷不占 TR01／TR02。危急病患缺少推床時可先由核心安排現場支援，入口檢傷與急救醫師待命可並行。原護理師仍在入口且資源可用時，優先沿用原人員及推床，自動模式直接接續。玩家確認接單與接人時仍在入口。改派時由接手者抵達後再轉送。

檢傷後依 Level 轉 ER 或 W01～W10。急救床滿載時維持原站位及占用推床，ER 釋出後按正常順位轉送。Dashboard 保留每位病患、接駁任務及位置。Staff 接管時可按「確認救護車交接」再「完成入口檢傷」。

Exp1／Exp2 的 CLI、CSV 欄位與分析工具維持相容。救護車案件現在有真實接駁、入口檢傷及推床占用，故資源負載、派工反應與等待數值可能與歷史結果不同。既有正式資料的基準提交為 `dfefa4efb8a176f6e90047424497683194667df3`，實際工作樹差異保存在各輪 `run.json` 與 `source.diff`。期末展示重整基於 `0ae6cf2`。 [實驗資料與方法](exp/README.md)

### 區網部署與切換

| 方案 | 連線方式 | 現場核對 |
| --- | --- | --- |
| A・iPhone 13 個人熱點 | 開啟「允許其他人加入」。PC、RPi 與觀眾手機加入同一個熱點。裝置相容性有問題時可開啟「最大化相容性」 | 由 PC 測 RPi TCP 7100，再用另一支手機測 PC 的 `/patient`。兩段都能互通才開始展示 |
| B・獨立 Wi-Fi 路由器 | PC 與 RPi 可由 LAN 線或 Wi-Fi 接入。觀眾手機加入同一路由器的 Wi-Fi | 關閉會阻擋用戶端互通的 AP／Client Isolation。用 DHCP 配發位址。可在沒有 WAN 或外部 Internet 時操作 |

1. 在 RPi 與 Linux PC 執行 `ip -4 -br addr` 找出展示介面的 IPv4。Windows PC 可用 `ipconfig`，macOS 可用系統設定的 Wi-Fi「詳細資訊」查看。比對目前使用的網卡。
2. RPi 將 C Core 綁到 `ER_BIND=0.0.0.0`，PC 設 `ER_CORE_HOST` 為 RPi 當前的區網位址。兩端使用同一個 `ER_CORE_PORT`，預設 7100，並在終端機安全輸入同一個 `ER_CORE_KEY`。FastAPI 以 `--host 0.0.0.0 --port 3000` 供區網存取，院內登入與角色權限照常使用。
3. 防火牆放行 PC 的 HTTP 3000 給展示子網路，RPi 的 TCP 7100 僅允許 PC 位址。PC 可用 `nc -vz "$ER_CORE_HOST" 7100` 測傳輸，再開啟 Dashboard 確認 C Core 與 WebSocket 已連線。
4. VirtualBox 優先用橋接網卡，客機以自己的區網 IP 提供 Dashboard。若 Wi-Fi 不支援橋接，改 NAT 並新增主機 TCP 3000 到客機 TCP 3000 的轉送，主機端監聽區網介面。手機 QR Code 使用主機區網 IP。若 C Core 也在同一客機，FastAPI 以 `127.0.0.1:7100` 連線即可。只有 Core 位於客機且 FastAPI 在外部時才需另配置 7100 轉送。
5. 手機熱點無法互通時，改接預先設定的獨立路由器。反向切換時把所有裝置重新加入熱點。重查 PC／RPi IP，更新 PC 的 `ER_CORE_HOST`、`ER_PATIENT_URL` 和防火牆後重啟 FastAPI。開啟新 PC 網址，確認 WebSocket、實體 LED 及另一支手機的掛號和 SOS，再投影新的 QR Code。維持原 C Core 程序及固定 `ER_SESSION_KEY` 可在服務重連後保留核心資料及相同主機名稱下的瀏覽器登入。

TCP Key、院內密碼、Wi-Fi 密碼由現場操作者保管。安裝依賴與更新程式在上課前完成，預設只啟動 LAN。啟動 FastAPI 前請將 `ER_PATIENT_URL` 指向手機可達的 `http://<區網位址>:3000/patient`，尤其是投影端使用 loopback 或 VM 既有轉送時。

**選用 Cloudflare Quick Tunnel**。在 PC 安裝 [官方 cloudflared](https://developers.cloudflare.com/tunnel/downloads/)，放入 `PATH` 或 `~/.local/bin/cloudflared`。完成上方 LAN 啟動後，另開終端機，以相同帳號、執行環境及 `ER_CORE_HOST`、`ER_CORE_PORT`、`ER_CORE_KEY` 執行下列指令。Pi 不需連上網際網路。

```bash
.venv/bin/python -m server.tunnel
```

- 指令只轉送 `127.0.0.1:3001` 的病患 Gateway，與 LAN 共用 C Core。請勿對外轉送管理服務 3000 或 TCP 7100。公開端自動配發虛構主訴，使用獨立的安全 Cookie 及 WSS。
- 通過外部 HTTPS 和 Core 健康檢查後，終端機才會印出 `Public` 網址。視角 8 自動更新 Public QR，亦可在 LAN 查看 `/api/demo/public-url`。現場先從行動網路測試掛號及 SOS。臨時網域的 DNS 可能延遲生效，程式會持續重試。
- Ctrl+C 關閉 Tunnel，重跑指令取得新網址。顯示「公開入口不可用」時請直接切回原區網或熱點，掃 LAN 備案。切換不需重設模擬。不同網域不共用瀏覽器 Session，原病例仍留在 Core。

## 展示操作

### 舊版自動模擬與手機介入

1. 用院內帳號登入 `/dashboard?developer=1`，到「進階設定」設定 Seed、初始病患 5～30（預設 15）、到院間隔 2～30 秒（預設 8）與速度 1～4 倍。按「重設模擬場景」時建立初始病患並停在暫停狀態，按「開始」後才推進。
2. 以手機開啟 PC 區網網址後進入 `/patient` 掛號。大螢幕自助報到區也提供掛號連結。P 和 S 共用照護流程，Dashboard 分別統計。病患可按「緊急求助」，頁面會分開顯示目前位置、目的地及進度。
3. 自動模式處理 P／S 和手機求助。醫護可在 `/staff` 接管任務或診療。暫停時，自動人物及處置時鐘一起暫停，人工操作仍可使用。重設自動模擬保留手機掛號、所有權及相關資源。既有「載入手動展示」會清空所有案件，請獨立展示。
4. 「緊急事件監控」顯示來源、等級、反應時間、護理師、推床、目的地與搶占紀錄，可在 Dashboard 指定現有病患觸發求助。GPIO 按鈕和模擬現場按鈴須由護理師確認抵達及關聯病患。

| 情境 | 操作與觀察 |
| --- | --- |
| A 正常運作 | 按 A 載入 15 位初始病患與九位護理師，再按開始 |
| B 自行到院危急 | 按 B 加入一般入口到院的第 1 級 S 病患，再開始模擬 |
| C 手機求助與搶占 | 在暫停且其他任務少的場景先按 C，再用手機掛號、求助及開始。既有帶位可被搶占，預設展示評估會安排急救。查看暫停隊列與恢復事件 |
| D 多重危急事件 | 用預設兩張 ER 床，暫停時按 D，再開始。觀察兩床獨立預留、第三位現場等待及床位釋放後補位 |
| E 急救至術後留觀 | 重設場景後按 E，再開始。觀察 ER → OR01 → 留觀 → 離院，可用 4 倍速縮短展示 |
| F 資源不足 | 在空閒場景按 F，套用 3 護理、2 一般診間、1 急救床、1 檢傷站、4 留觀床、1 推床及 2 秒到院間隔 |
| G 不可搶占 | 等大螢幕出現載人推床或已就緒的急救／手術支援，再按 G 加入三位危急病患。觀察既有任務繼續及人力不足時的排隊 |

可另外觸發「救護車抵達」「同時求助與搶占」「接單逾時」或「床位壓力」。手動展示時，以 N01 把 P07 評為第 1 級，依 Dashboard 指派由護理師送至 ER01。護理支援接單並確認抵達後，D04 可開始急救，完成時選「需要手術」。第二張轉送把病患送往 OR01，由支援護理師和 D06 確認並處置。第三張轉送到 B01，留觀後由主責醫師確認出院。

### 留觀照護 Demo

1. 在 Dashboard 登入後，從手機掛號 P07。以 N01 檢傷，再以 D02 診療並安排病床。護理師以推床送抵 B01，手機顯示 D02 為主責。
2. 展開「留觀參數與展示情境」，可先縮短巡房間隔。用 N09 接單並走到床邊，等待評估時間，選「需要醫師複診」。Dashboard 顯示複診任務，D02 接受後出發，R2 暫停叫號。到床後開始複診，完成並返回後恢復叫號。
3. 選「留觀病患突然危急」，或在病患頁按 SOS 並由護理師確認危急。B01 保留至轉送護理師實際接人，急救團隊接手後才變更主責。
4. 驗證術後照護時，先用情境 E 自動展示急救、手術及留觀。也可手動轉送至 OR01 並由 D06 完成手術，確認術後入住與主責，再使用「術後病患異常」觸發複診。
5. 「主責醫師診療中」「主責醫師手術中」和「急救滿載時留觀危急」需先準備對應占用狀態。「多床同時到達巡房期限」需至少兩位留觀病患。「同時需要多張推床」需先設定 Seed 並重設自動場景，保留足夠可用病床，再啟動模擬。
6. 要展示複診改派，可在手動模式再觸發一次「留觀病患需要醫師複診」。讓主責醫師略過接單，保留另一位可用醫師，等待 `ER_ACK_TIMEOUT` 秒後即可看到原診間恢復叫號、代理醫師收到任務。

### 即時診間排程與績效

「診間排程」顯示各診療資源的正式病患、階段、時間、預計下一位及使用率。下方分成一般候診、急救等待和手術等待三張表。一般候診顯示實際檢傷、動態優先權、Aging 提升幅度、候診時間與預計診間。急救表顯示滿床、現場支援與預計急救床，手術表顯示手術緊急程度及 OR01 狀態。

「資源與績效」可匯出 CSV。一般候診統計使用候診時鐘。緊急回應、急救床預留至接人、吞吐量與使用率採實際經過時間。使用率的分子是忙碌或預留的資源時間，分母是各段的啟用容量乘以實際經過時間。比較不同配置時可固定 Seed、倍速及執行時間。載入手動展示會重設使用率觀測區間。CSV 同時包含巡房完成與逾期、複診反應、暫停叫號、留觀再急救及分流等待。巡房延遲與留觀耗時使用該任務的時鐘，複診通報至抵達與資源使用率採實際時間。

選擇 Bounded Aging，等待 Ready。此時一般診間已在看診，較早入列的第 5 級病患仍是 Priority 5。開始後觀察他完成 15 秒、30 秒候診時的順位。同順位時等得較久者優先，檢傷仍顯示 Level 5。要展示重新分流，可讓另一位候診中的第 3 級病患按手機求助，護理師抵達後將其評為第 1 級。病患會轉入急救等待，手機仍顯示先前累積的一般候診時間。

### 手動展示場景

在醫護端登入並展開「展示控制」。載入下列手動場景會重置 C Core 中的所有案件，適合在獨立展示時使用。

### P08 看診中求助與小護士動畫

1. 載入「P08 看診與求助」。大螢幕顯示 D02 在診療室 2 看診，P06 在候診區 A。P08 完成診療後解除 P06 的叫號暫緩。
2. 病患頁按「開啟 P08」，再按紅色「緊急求助」。診療室 2 高亮，依 Dashboard 顯示的護理師切換角色，可看到「P08｜診療室 2｜緊急評估」。停 10 秒確認護理師仍在待接單。
3. 護理師按「接單並出發」。核心依路徑決定緊急行程時間，病患手機同步顯示護理師前往。到門口後停 10 秒，護理師繼續等待確認。行走中重新整理或 WebSocket 重連會依核心出發時間恢復位置。減少動態效果時會直接顯示門口位置。
4. 護理師按「已抵達」後進入診間。一般緊急評估可提早確認，人物會沿剩餘路徑進入診間。
5. 按「完成評估」，預設保留原檢傷級別。求助提示解除，護理師返回護理站，P08 繼續看診。

### 現場按鈴與同步完成診療

1. 接續 P08 場景，在醫護端按「模擬候診區 A 按鈴」，或按 RPi 實體按鈕。候診區 A 亮起，任務最初只有地點。
2. 切換至當次指派的護理師，接單並確認抵達。在「現場病患」選 P06，按「確認病患」。另一支手機可從病患頁「開啟 P06」觀察同步。
3. 評估 P06 時，另一支醫護手機切換 D02，按 P08 的「完成看診」。診間釋出，護理師繼續評估 P06。P06 的當次求助結束後可收到診間叫號。

### P07 一般看診

1. 載入「P07 一般看診」。在病患手機輸入模擬症狀，選候診區 A 掛號。取得 P07 並開始等待檢傷。
2. 醫護頁切換 N01，從待檢傷名單挑選 P07，按「開始檢傷」。等護病雙方抵達，再填入級別和臥床／留觀需求後按「完成檢傷」。核心依候診順位派診。P07 收到「請至診療室 2」，診間保留給 P07。
3. 可在叫號後、開始看診前按求助。派工地點是病患仍所在的候診區 A，診間目的地仍為診療室 2。
4. 病患到診間後，D02 按「開始看診」。目前位置更新，等待時間定格。再選「離院」或「等待病床」並按「完成看診」。選離院會釋出診間。選等待病床則原地等候，核心預留床位並派推床。護理師確認接走病患後，才釋出原診間並叫下一位。

### P07 推床展示

1. 在醫護頁登入，開啟「展示控制」並按「載入 P07 推床展示」。在獨立病患手機或無痕視窗掛號，取得 P07。開啟 `/dashboard` 觀看急診平面圖。
2. 醫護端切換 N01，展開 P07，按「開始檢傷」。勾選「看診後可能需要留觀床」，填好級別，再按「完成檢傷」。病患收到診療室 2 的叫號。
3. 切換 D02，按「開始看診」，完成後選「等待病床」。P07 留在診療室 2。核心為 P07 預留 B01，並建立一張推床任務。手機分開顯示目前位置和目的床號。
4. 依 Dashboard 指派切換護理角色（空白場景通常為 N03），按「接單並前往」。護理師先走到護理站旁的推床停放區，再推著 T01 沿走廊進診療室 2。
5. 按「已接到病患」。診間釋出，病患手機顯示「移動中」。大螢幕的 P07 半躺在有輪推床上，護理師沿走廊推到 B01 旁。此時重新整理、切到其他分頁再返回，畫面依 C 核心時間戳恢復。到床旁仍維持「已預留」。
6. 醫護手機按「確認送達」。B01 改成「已入住」，病患目前位置更新為 B01。護理師推著空床返回停放區，歸還後 C 核心才釋出護理師與 T01。病況穩定且無待處理事項時，由主責醫師在「我的主責病患」確認出院。

### 搶占與接單逾時

1. 載入手動場景「搶占」。N03 有一張待接單的一般帶位，其餘八位正在工作。用病患手機開啟 P07 並求助，觀察原任務暫停與派工。
2. 護理師完成緊急評估後，觀察原任務以相同 ID 恢復。在自動情境 C 可觀察步行重新派工、恢復及暫停任務列表。
3. 要展示逾時，可用 `ER_ACK_TIMEOUT=5` 重啟 C 核心，載入 P08 場景並求助。讓首位護理師略過接單，核心會改派可用護理師。舊指派失效。

## 自動測試

```bash
make -C rpi
.venv/bin/python -m unittest discover -s tests -v
```

整合測試會在獨立埠啟動 C 與 FastAPI，涵蓋既有手機流程、併發求助、重連、固定 Seed、人工接管與模擬並行、急救室支援、搶占、逾時、滿床補位、兩支手機重複操作、三張推床的資源競爭、P/S 混合排程及手機求助在接管、暫停與重設後的行為。

候診驗收包括 20 位同時掛號、兩個檢傷站限制、十台推床占滿、病患保留原車、重連及臥床病患急救。留觀驗收包括多張推床並行及資源保護、巡房逾時與替補、複診逾時改派與舊指派失效、延長留觀，以及暫停模擬時由人員確認急救並讓醫師走回支援。

新增驗收涵蓋手機 SOS 與現場按鈴確認 Level 1 後的坐姿病患接送、救護車急救候床保留原推床，以及 Demo 7 的四床巡房、床數調整、指定目標、醫師通知和 Reset。Chromium 正式情境測試也核對緊急卡片、地圖聚焦和留觀倒數。

已安裝 Playwright 和 Chromium 時，可用 `.venv/bin/python tests/run_browser.py browser_views.py browser_players.py` 在獨立埠驗收八個視角、手機及多人操作。`tests/test_public.py` 使用本機 Gateway 測試權限、並行 SOS 與雙 QR，執行時不啟動公開 Tunnel。

逐支執行下列瀏覽器驗收需要先以 `ER_DEMO=1` 啟動兩個程式，並讓 C 使用預設 30 秒接單逾時。請使用獨立展示資料，測試會載入並清除場景。

```bash
.venv/bin/python -m pip install playwright
.venv/bin/python -m playwright install chromium
.venv/bin/python tests/browser_demo.py
.venv/bin/python tests/browser_simulation.py
.venv/bin/python tests/browser_transport.py
.venv/bin/python tests/browser_mixed.py
.venv/bin/python tests/browser_schedule.py
.venv/bin/python tests/browser_rescue.py
.venv/bin/python tests/browser_observation.py
.venv/bin/python tests/browser_presentation.py
.venv/bin/python tests/browser_controller.py
.venv/bin/python tests/browser_waiting.py
.venv/bin/python tests/browser_care_paths.py
.venv/bin/python tests/browser_priority.py
```

有系統 Chromium 時可設定 `ER_CHROMIUM=/usr/bin/chromium`。可用 `ER_TEST_URL` 指定測試網址，或用 `ER_SCREENSHOT` 指定截圖路徑。新版瀏覽器驗收會檢查人物位置與走廊軌跡、減少動態效果、重整及重連、D04 支援與模擬控制。推床驗收涵蓋取床、接人、兩張推床並行、走廊、切換分頁、床旁等待和歸還。推床停在床旁時也會斷開並重建 WebSocket，確認床位仍保留到手機確認。可用 `ER_TRANSPORT_SCREENSHOT` 儲存床旁等待截圖。混合展示會確認 P07 的手機求助動畫隨模擬暫停與恢復，同時核對 P/S 的各自人數。診間排程驗收涵蓋候診排序、評估後升序、診間釋放、P/S 混合候診和 ER 接診。可設 `ER_SCHEDULE_SCREENSHOT` 保存診間排程畫面。

`browser_waiting.py` 驗證留觀需求病患的步行、臥床病患原位等待、W01 占用、推床用盡及原車轉送途中重整與重連。`browser_care_paths.py` 驗證模擬暫停後人工接管、急救三方抵達及護理師返站途中改道。
`browser_priority.py` 驗證空推床走廊暫放、緊急任務改道、模擬暫停、重整與重連、原車恢復及入住。

GPIO 掃描的測試資料涵蓋 16 鍵、去彈跳、按下、放開、方向鍵長按、模糊多鍵，以及注入同一 C Core 事件佇列。控制器的 Chromium 驗收會量測實際插值座標，另確認虛擬鍵盤、兩個 Dashboard、命中及減少動畫模式。

## 目前限制與實體驗收

- 案件、照護歷史與統計保存在 C 程序記憶體。每位病患保留最近 32 筆照護事件，另有最近 48 位已回收 S 病患的歸檔供其主責醫師查閱。Dashboard 重整或 WebSocket 重連可復原狀態。C Core 重啟會清除記憶體資料。
- 平面圖沿門口與走道插值。加候區使用分列排列。大量病患同時集中或在走廊交會時仍可能互相遮擋。自助報到區提供手機掛號連結，可直接使用上方列出的區網網址。
- 一位醫師加一位護理師代表急救或手術。固定 Seed 控制隨機事件，操作時間仍會影響跨案件的先後。
- 實體 RPi 驗收需確認 GPIO 晶片、line offset、權限及接線。薄膜鍵盤支援單鍵操作，需在實機驗證 GPIO 邊緣、輪詢與按鍵對照。按鈴驗證去彈跳，再用兩支手機完成接單、抵達、關聯及評估，同時核對實體區網重連及執行中推床的保護。

## New Features（新增功能）

Dashboard 的平面圖保留人物動畫。可點選人物、載人推床或事件旁的 ID，也可在「追蹤人物」輸入 ID。切換全院、聚焦、跟隨可改變鏡頭。Case View 維持可見，顯示相關任務、資源與搶占事件。暫停、倍速、死神目標與揮刀結果沿用原有操作，狀態和提示顯示在平面圖。進階設定與詳細資訊可收合。

進階設定的「自動新增病患」可切換至 OFF 並套用，讓現有病患繼續完成流程。手機掛號、B 鍵救護車及原有事件仍可操作。重新開啟後從下一個正常到院間隔開始。Pause／Resume 保留設定及場景階段；Reset 重新開啟自動到院並清除 H。啟動其他 A～G 情境也會清除 H 的剩餘突發事件。

在開發版 Dashboard 的進階設定展開舊版 Demo Scenarios，確認 H 的起始人數、低負載間隔、低負載時間、突發時間與人數，再按「H・擁塞與恢復」。預設先低負載 40 秒，接著在 12 個模擬秒內安排 28 人到院，再回到每 20 個模擬秒一人。H 使用畫面 Seed、現有倍速及目前資源限制。可暫停、Reset 或切換場景停止 H，也可切到 Drain 觀察隊列消化。平面圖的小型 LED 同步顯示 C Core 的綜合負載及隊列判斷。

### Hospital Resource Load Indicator

C Core 以當下占用或預留數除以啟用容量，得到 0～100% 的各資源比率。護理師使用率計入已派工至完成前的占用，診間、急救床、留觀床與推床包含核心預留。負載分數使用這些即時比率及候診壓力。既有 CSV、實驗欄位及「資源與績效」的時間加權歷史使用率沿用原有尺度與欄位。

| 分數項目 | 權重 |
| --- | --- |
| 護理師 | 25% |
| 一般診間 | 20% |
| 急救床 | 20% |
| 留觀床 | 10% |
| 推床 | 10% |
| 候診壓力 | 15% |

設 `N` 為待檢傷、一般候診、急救床、手術及留觀候床的隊列人數，`T` 為其中最長的等待秒數，`U` 為各等待病例的急迫性權重總和。Level 1～5 權重為 1.0、0.8、0.6、0.4、0.2，待檢傷固定 0.4，等手術使用手術緊急等級 1～3 的對應權重。候診壓力為

```text
50 × min(1, N / N_ref) + 30 × min(1, T / T_ref) + 20 × min(1, U / N_ref)
```

`ER_LOAD_QUEUE_REFERENCE` 預設 10 人，`ER_LOAD_WAIT_SECONDS` 預設 120 秒，可依課程場景設定。這些權重、尺度及門檻屬課程模擬設定，未經臨床驗證。

Load Score 未滿 50% 為綠，50% 至未滿 80% 為黃，80% 起為紅。隊列達 `ER_CONGESTION_YELLOW`（預設 5 人）或 `ER_CONGESTION_RED`（預設 10 人）時至少使用對應顏色。急救床全滿且仍有需要急救的病患等待時立即亮紅。一般升級持續 3 秒、降級持續 5 秒，可設定 `ER_CONGESTION_UP_MS` 和 `ER_CONGESTION_DOWN_MS`。模擬時使用模擬時鐘，暫停會凍結一般遲滯計時。Dashboard 與實體 LED Thread 共用 C Core 判定結果，Dashboard 額外顯示候選色、原因和急救滿載警示。

C Core 預設沿用 Original 與固定步行時間。新版實驗以相同角色候選規則及路徑時間模型比較 Fixed-order、EAT、ECT。Experiment 2 使用選定策略比較 Low、High、Burst，並保存每次 Run 的 LED 時間線。舊資料仍可直接重繪。 [實驗方法與指令](exp/README.md) · [Ubuntu VM 驗證結果](verification/verification.md)

### PC 啟動與重現

在專案根目錄執行。

```bash
make -B -C rpi
.venv/bin/python -m pip install -r server/requirements.txt -r exp/requirements.txt
ER_DEMO=1 ./rpi/er-core
```

在另一個終端機執行，並開啟 `http://127.0.0.1:3000/dashboard`。

```bash
ER_DEMO=1 .venv/bin/python -m uvicorn server.app:app --host 127.0.0.1 --port 3000
```

```bash
.venv/bin/python -m unittest discover -s tests -v
.venv/bin/python -m pip install playwright==1.65.3
.venv/bin/python -m playwright install chromium
.venv/bin/python tests/run_browser.py
.venv/bin/python exp/exp1/run.py --pilot --config exp/exp1/role-aware.json
.venv/bin/python exp/exp1/run.py --config exp/exp1/role-aware.json
.venv/bin/python exp/exp2/run.py --pilot --config exp/exp2/role-aware.json
.venv/bin/python exp/exp2/run.py --config exp/exp2/role-aware.json
# 改成 Runner 印出的結果目錄
.venv/bin/python exp/exp1/analyze.py exp/results/exp1/20261206T180938Z-formal-85f996
.venv/bin/python exp/exp2/analyze.py exp/results/exp2/20261206T181119Z-formal-b57756
```

### Raspberry Pi Smoke Test

實體驗證目前為 **NOT RUN**。在 PC 輸入可 SSH 登入的 Pi 帳號與位址，將目前工作目錄的 C 原始碼同步到 Pi 的新目錄。此方式會納入尚未提交的變更。

```bash
read -r -p 'Pi SSH destination (user@host): ' er_pi
er_pi_dir="er-command-smoke-$(date +%Y%m%dT%H%M%S)"
ssh "$er_pi" "mkdir -p ~/$er_pi_dir/rpi"
tar -C rpi --exclude=er-core --exclude=er-core-gpio -cf - . | ssh "$er_pi" "tar -xf - -C ~/$er_pi_dir/rpi"
printf 'Pi 工作目錄：~/%s\n' "$er_pi_dir"
openssl rand -hex 32
```

在 Pi 切換至上一步印出的目錄，編譯並啟動。兩端以 `read -s` 輸入同一組剛產生的金鑰。開放 TCP 7100 供 PC 存取。

```bash
sudo apt install build-essential pkg-config
make -B -C rpi
read -rs -p 'Core key: ' ER_CORE_KEY; printf '\n'; export ER_CORE_KEY
ER_DEMO=1 ER_BIND=0.0.0.0 ER_CORE_PORT=7100 ./rpi/er-core
```

在 Pi 另一視窗用 `ss -ltn 'sport = :7100'` 確認監聽。在 PC 專案根目錄啟動 FastAPI，將 Core Host 設為 Pi 的區網 IP。

```bash
read -r -p 'Pi LAN address: ' ER_CORE_HOST; export ER_CORE_HOST
read -rs -p 'Core key: ' ER_CORE_KEY; printf '\n'; export ER_CORE_KEY
ER_DEMO=1 ER_CORE_PORT=7100 .venv/bin/python -m uvicorn server.app:app --host 127.0.0.1 --port 3000
```

PC 可用 `curl -fsS http://127.0.0.1:3000/api/state/dashboard | .venv/bin/python -c 'import json,sys; s=json.load(sys.stdin); print(s.get("instance")); assert s["online"]'` 確認已讀到 Pi 狀態。開啟 Dashboard 並以展示帳密登入，開始模擬、選取並跟隨一個人物，再用虛擬鍵盤的 B、1、3、5 確認救護車、死神與目標狀態。

### LED GPIO 與獨立測試

需先確認 Pi 型號、gpiochip、三個 line offsets、LED 模組極性、電壓與限流電路。GPIO line offset、BCM 編號與排針位置須按實際設備查核。請使用與既有鍵盤、選配按鈴及其他程式不同的線路。Core 在鍵盤／按鈴之後請求 LED lines，核心會拒絕已占用的輸出。

```bash
sudo apt install libgpiod-dev gpiod
make gpio
gpioinfo
read -r -p 'LED chip (device path): ' ER_LED_CHIP
read -r -p 'LED offsets (green,yellow,red): ' ER_LED_LINES
read -r -p 'Active-low (1=yes, 0=no): ' ER_LED_ACTIVE_LOW
export ER_LED_CHIP ER_LED_LINES ER_LED_ACTIVE_LOW
ER_LED_MODE=gpio ./rpi/er-core-gpio --led-test
```

獨立測試依序亮綠、黃、紅再關閉。完成後可在相同變數下用 `ER_LED_MODE=gpio ER_DEMO=1 ER_BIND=0.0.0.0 ER_CORE_PORT=7100 ./rpi/er-core-gpio` 啟動整套 Core。LED 預設停用，PC 可用 `ER_LED_MODE=mock ./rpi/er-core --led-test` 驗證輸出序列。完整接線與實體按鍵、按鈕和 LED 驗收留待硬體整合。


### Emergency Audio Indicator 蜂鳴器

Raspberry Pi 示範將 Active Buzzer 的訊號線設為 GPIO18（BCM），即實體第 12 腳。鍵盤保留 Rows 5、6、13、19 及 Cols 12、16、20、21，緊急按鈴用 17，綠／黃／紅 LED 建議使用 22／23／24。確認 `gpioinfo` 的 chip 和 offset 後配線。蜂鳴器 GPIO 禁止與鍵盤、按鈴或 LED 共用同一 line。

Active Buzzer 以電位切換控制。接線前查資料表，核對 3.3 V 邏輯、供電及電流。有獨立供電、較高電流或感性負載的蜂鳴器使用合適的驅動電路與保護元件，共用接地。Passive Buzzer 需要另外的音頻驅動。請勿將 5 V 接到 Pi GPIO。

| 變數 | 作用 |
| --- | --- |
| `ER_BUZZER_MODE` | 預設 `off`。可選 `mock` 或 `gpio` |
| `ER_BUZZER_CHIP` | 預設 `/dev/gpiochip0` |
| `ER_BUZZER_LINE` | GPIO 模式需指定 line offset。展示例為 `18` |
| `ER_BUZZER_ACTIVE_LOW` | 預設 `0`。低電位啟動的模組設 `1` |
| `ER_BUZZER_DURATION_MS` | 預設 `1000`。長音使用此真實毫秒數 |

用 `ER_BUZZER_MODE=mock ./rpi/er-core --buzzer-test` 測長響、短響兩次及關閉。RPi 先正常停止使用 GPIO 的 Core，再使用 `ER_BUZZER_MODE=gpio ER_BUZZER_LINE=18 ./rpi/er-core-gpio --buzzer-test`。模組需反相時加 `ER_BUZZER_ACTIVE_LOW=1`。Mock 會輸出 ON／OFF、類型、事件 ID、單調時鐘毫秒與實際輸出電位。

GPIO 按鈴、手機 SOS、Staff 模擬按鈴、首次進入 RED、留觀確認危急，以及硬體互動成功建立緊急評估任務會發出長音。救護車到院是 200 ms、間隔 200 ms、再響 200 ms。重複請求沿用同一緊急任務時不重響。多個有效 SOS 共用最新的響鈴截止時間，醫療任務仍分開處理。

蜂鳴器執行緒平時用 Condition Variable 等待，響鈴使用 `CLOCK_MONOTONIC` 並獨立於模擬倍速。Core 只提交有效事件。短音可由長音中止，並行警示以固定容量合併。System Reset 取消本場全部舊提示。舊版模擬 Reset 仍只取消對應的模擬提示。程序退出會關閉輸出並釋放 GPIO。GPIO 設定或初始化失敗只停用蜂鳴器。
