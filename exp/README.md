# 排程策略與工作負載實驗

Experiment 1 以配對 Seed 比較 Original、Earliest Arrival Time (EAT) 與 Earliest Completion Time (ECT)。Experiment 2 固定 Original，觀察不同到院速率下的隊列、利用率、吞吐量與突發後恢復。正式結果保存在 [Exp 1](results/exp1/) 與 [Exp 2](results/exp2/)，執行紀錄在 [verification/log/exp](../verification/log/exp/)。

## 方法

- 每個條件都使用全新的 C Core 與 FastAPI。使用預設資源配置（9 位護理師、3 間一般診間、2 張急救床、1 間手術室、2 個檢傷站、10 張留觀床與 10 台推床），以相同 `make -B -C rpi` 的 `-O2` 編譯條件及 5 秒展示步行設定執行。
- Core 使用 250 ms 固定步進的實驗時鐘。每個模擬秒記錄一次完整排程狀態的指標，啟停由 FastAPI 驗證，資料由 C Core 的 TCP 回應讀取。這個模式僅由 Runner 在獨立本機埠開啟，量測單位是**模擬秒**。
- 每輪有 5 位同 Seed 的既有模擬生成病患。Runner 在執行前產生 CSV 到院軌跡，包括到院時間、檢傷級別、救護車來源、留觀需求及初始延遲。以相同 Seed 比較時，Experiment 1 的三份軌跡逐位元相同，可核對 SHA-256。自動定時到院與其連帶的群體求助在實驗模式由軌跡取代。病程、照護結果及事件仍由核心產生，可能因排程而異。
- Pilot 用 Seed 31，正式試驗用 43、77、103。Experiment 1 觀測 240 秒，第 4 秒開始每 6 秒到院一位，注入到第 219 秒為止。Experiment 2 觀測 300 秒。Low 每 20 秒、High 每 4 秒到院一位。Burst 在第 60 至 99 秒每 2 秒到院一位，其餘時間採低負載。三種負載重用相同 Seed 的到院需求序列前綴。容量不足則記錄拒絕，保留原始需求列。

| 派工策略 | 候選人排序 |
| --- | --- |
| Original | 依原有各任務的護理師偏好順序 |
| EAT | 用既有走廊路徑與候選人的當前位置估算到首個服務位置的時間。取床時首站為預留推床所在位置 |
| ECT | 由 EAT 加上適用的接人、轉送、交接、回收或處置估算時間。檢傷考慮護理師與病患並行到站，採兩者較晚的時間再加服務時間 |

候選人限定在可派工護理師中，同估計時間沿用原有偏好排序。多數任務取床後的各段與服務時間對同一任務的所有候選人相同，ECT 和 EAT 因而常選到相同人選。檢傷的並行抵達可以形成實際的排序平手差異。兩者透過候選人的路徑估算排序，核心實際執行的一般任務仍使用原有固定步行時間，限制了可觀測的改善。Pilot 和正式執行都保留了人選與時間資料。P0/P1、P2、醫師、資源限制、FCFS、Aging、安全搶占規則沿用原有行為。

## 指標

| 指標 | 定義 |
| --- | --- |
| P3/P4 完成時間 | 任務建立至標記 DONE。以第一次出現在樣本中的優先權分組，已完成任務提供平均與最大值 |
| P0/P1 反應時間 | 任務建立至核心記錄首次可用的抵達時間。轉送到達點是接到病患，臨床支援是到達支援位置 |
| 一般候診 | 採核心的累積一般候診時間。已開始一般診療的樣本列出平均與最大值，觀測結束的積壓以隊列資料保留 |
| 隊列 | 每秒記錄一般、急救、手術、檢傷、留觀候床長度，以及等待、暫停和安全停車中的護理任務數。病患隊列總和以各隊列的條目計算 |
| 使用率 | 依核心 `performance.utilization` 計算六項資源的忙碌、分配或預留容量時間比例 |
| 吞吐量 | 核心 `visits_done` 除以觀測分鐘，另列離院人數 |
| 完成及未完成 | 追蹤每輪出現過的任務 ID，觀測結束時統計 DONE 與仍在處理或等待的任務 |
| 搶占及恢復 | 使用核心累計的 `preempted`、`resumed` 計數 |
| 突發恢復 | 突發結束至病患隊列回到突發前最大值以下或相等，且維持至少 10 個連續樣本。觀測內沒有達標時標為 `not_recovered`，時間留空 |

每個條件保留 `arrival-trace.csv`、`events.csv`、`tasks.csv`、`timeseries.csv`、`final-state.json`；每輪保留設定、Git 基準版本與工作差異雜湊、執行檔雜湊、環境、Seed 和 `summary.csv`。樣本間非常短的狀態以及事件環形緩衝區保留上限會影響記錄解析度。分析以 Seed 為單位計算平均、最小與最大，欄位 `n` 保留有效樣本數。少量 Seed 適合課程探索與負載觀察。

## Feature Freeze 實驗版本

期末展示的開機 Aging 為 15 個模擬秒。Runner 會在每次實驗開始前套用設定檔的 `aging_interval`。舊設定檔缺省時採歷史實驗的 60 秒，新輸出的 `config.json` 記錄實際間隔，原有 CSV 欄位維持相容。

新版設定是 `exp/exp1/role-aware.json` 和 `exp/exp2/role-aware.json`。原有 `config.json` 與歷史結果可繼續使用。正式到院軌跡、Seed、初始病患、資源配置及觀測秒數都沿用上一輪。

P3/P4 優先群組為 N01–02 檢傷、N09 巡房／候診巡視，其餘一般護理與轉送為 N03–05。排除停用、忙碌或本次不可選的護理師。主要群組沒有可用人員時，三策略都按原有偏好順序尋找第一位支援。原有完整偏好為檢傷 1–9、一般 3/4/5/1/2/6/7/8/9、巡房 9/3/4/5/8/6/7/1/2。急救評估偏好為 6/7/3/4/5/8/9/1/2，臨床急救支援為 7/6/8/3/4/5/9/1/2，手術支援為 8/7/6/3/4/5/9/1/2。支援仍允許跨區。Fixed-order 在群組內使用原有順序，Original 則保留完整歷史模式。EAT、ECT 在同一優先群組內比較時間，同分使用原有順序。P0/P1 和 P2 維持原規則。

新版三策略均使用 `ER_ROLE_AWARE=1 ER_ROUTINE_TIMING=route`。一般護理師前往第一站和去接人的空車段用原有走廊路徑的距離換算毫秒，核心的到達／接人門檻與動畫使用同一時間。病患自行移動、載人段、交接後回收維持既有固定時間規則。ECT 加入空車、載人、交接、回收及適用的固定服務時間；檢傷考慮病患與護理師的較晚到達。下游時間相同時 ECT 與 EAT 經常等價。正常 Dashboard 預設沿用固定時間，原有緊急路徑計時保持一致。

新增護理師個別忙碌毫秒在 Core 擷取，每次指派（包括恢復與改派）計數一次。Cross-role 統計 P3/P4 指派至優先群組外的人員。N06–08 的 routine busy time 是合計的護理師秒。個別使用率以各 run 的觀測時間為分母。Congestion 的隊列由 Core 計算，Runner 逐樣本核對與原有各隊列的合計一致；`changed_ms` 使用模擬時間，`wall_seconds` 僅記錄主機實際執行耗時。LED 累積時長由 Core 以狀態切換分段計算；圖使用每個 Run 的實際每秒採樣。原始資料缺少 LED 欄位時仍可重繪其它指標。

```bash
.venv/bin/python -m pip install -r server/requirements.txt -r exp/requirements.txt
make -B -C rpi
.venv/bin/python exp/exp1/run.py --pilot --config exp/exp1/role-aware.json
.venv/bin/python exp/exp1/run.py --config exp/exp1/role-aware.json
.venv/bin/python exp/exp2/run.py --pilot --config exp/exp2/role-aware.json
.venv/bin/python exp/exp2/run.py --config exp/exp2/role-aware.json
# 使用 Runner 印出的路徑，也可使用具有 summary.csv 的歷史路徑
.venv/bin/python exp/exp1/analyze.py exp/results/exp1/20261206T180938Z-formal-85f996
.venv/bin/python exp/exp2/analyze.py exp/results/exp2/20261206T181119Z-formal-b57756
```

分析以 Matplotlib Agg 產生 220 DPI PNG。新版執行與圖表紀錄分別為 `verification/log/exp/<experiment>-<run-id>/runner.log` 和 `analyzer-*.log`。結果目錄另附 `source.diff`、來源檔案雜湊及可執行檔雜湊。
