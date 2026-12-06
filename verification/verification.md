# ER Command Ubuntu VM 驗證

## 2026-12-07 Feature Freeze 驗證

Ubuntu 24.04.3 LTS VMware，Linux 6.8.0-90-generic，GCC 13.3.0，Python 3.12.3，Playwright 1.65.3，Matplotlib 3.10.8。HEAD 與保留的 `baseline-original` 均為 `dfefa4efb8a176f6e90047424497683194667df3`，執行使用工作樹變更，實驗目錄包含 `source.diff`、來源檔案與執行檔 SHA-256。沒有變更原有測試。

### 編譯與基準調查

| 項目 | 狀態 | 結果 |
| --- | --- | --- |
| 修改前 Release | PASS | 保存 Git status、HEAD、既有 diff，從歸檔的舊工作樹再次獨立編譯。 [版本](log/tests/20261207T014951-before/version.log) · [隔離 Build](log/tests/20261207T015832-before-isolated/build.log) |
| 修改前兩項 Integration | FAIL | 全推床忙碌及人工接管案例，隔離重跑兩項都失敗。首次重現亦有 503 與缺少狀態欄位。 [首次](log/tests/20261207T014951-before/core.log) · [隔離](log/tests/20261207T015832-before-isolated/core.log) |
| 修改前三項 Chromium | FAIL | 隔離原版的 care paths、priority、simulation 均失敗。第一次在原工作樹跑測試時，最後一項讀到更新中的頁面，因此以隔離紀錄為準。 [隔離](log/tests/20261207T015832-before-isolated/browser.log) |
| 修改後 Release | PASS | GCC `-O2 -Werror`，exit 0。 [Build 與 SHA-256](log/tests/20261207T015800-final/build.log) |
| libgpiod GPIO 編譯 | PASS | Ubuntu libgpiod 1.6.3，使用在暫存目錄解開的原生開發套件，`make gpio` exit 0。 [GPIO Build](log/tests/20261207T015800-final/gpio-retry.log) |
| Pi 實機、GPIO 電氣接線、實體鍵盤／按鈕／LED | NOT RUN | 本輪存取範圍是 Ubuntu VM。 [Smoke Test 指令](../README.md#raspberry-pi-smoke-test) |

在原版及修改版都觀察到 localhost 503、socket timeout 和快照缺少狀態欄位，並行測試時 VM load average 曾超過 20。這些執行中的 503 會讓後續狀態斷言和前置條件失敗。已有資料不足以把全部失敗歸因於環境，個別資源／動作斷言仍以實際結果保留。未修改原有 timeout 或斷言。

### Regression 與新增測試

| 項目 | 狀態 | 實際證據 |
| --- | --- | --- |
| 新增派工、ETA、到院與 LED 邏輯 | PASS | Fixed-order／EAT／ECT 在 3 位護理師條件下測試；驗證檢傷並行抵達、合法跨角色、門檻 0／4／5／9／10、3／5 秒穩定期與即時緊急覆蓋。 [串行 Log](log/tests/20261207T015800-final/new-core-serial.log) |
| Drain、場景 H、Keypad、Reset Stress | PASS | 同一串行執行 6 項全通過，exit 0。驗證手機掛號、手動救護車、暫停／恢復、重啟定時到院、重設及承接先前的 60 次重設並行輪詢。 [串行 Log](log/tests/20261207T015800-final/new-core-serial.log) |
| H 預設參數 Pilot 與 GPIO Mock | PASS | Seed 42、4×、28 位突發病患，峰值 26。恢復期先回到低負載，再切 Drain，於模擬時間約 340.6 秒回綠，診療完成 30 件。Mock 記錄綠／黃／紅和結束時 OFF。 [實測 Log](log/tests/20261207T015800-final/scenario-h-pilot.log) |
| Dashboard 功能與 390 px 寬度 | PASS | Chromium Case View 舊測試和新增的收合、H、LED、Drain 測試依序通過，exit 0。 [串行 Browser Log](log/tests/20261207T015800-final/browser-feature-serial.log) |
| 已知兩項 Core 個別重跑 | PASS | 原本的全推床忙碌與人工接管測試都在最終版本串行通過，exit 0。隔離原版曾回傳 503，保留該輪紀錄與條件。 [串行 Log](log/tests/20261207T015800-final/core-targeted-serial.log) |
| 第一輪全套 Core Regression | FAIL | 原有 51 項皆有執行，並行時出現成批 503、socket timeout 和缺欄快照。 [A](log/tests/20261207T015800-final/core-1.log) · [B](log/tests/20261207T015800-final/core-2.log) · [C](log/tests/20261207T015800-final/core-3.log) · [D](log/tests/20261207T015800-final/core-4.log) |
| 第一輪全套 Chromium Regression | FAIL | 含原有 11 個腳本和 2 個新功能腳本。部分測試因狀態更新及點擊逾時失敗；另外發現既有測試需要 A～G 控制初始可見，已恢復為預設展開、仍可手動收合。 [A](log/tests/20261207T015800-final/browser-1.log) · [B](log/tests/20261207T015800-final/browser-2.log) |

| 降低並行度後的 Core 全套 | PASS | 三組各 17 項，共 51 項原有 C／HTTP／WebSocket 整合測試，全數通過，exit 0。原有 Keypad 在新增測試串行批次通過，原有測試總計 52／52。 [A](log/tests/20261207T015800-final/core-low-concurrency-1.log) · [B](log/tests/20261207T015800-final/core-low-concurrency-2.log) · [C](log/tests/20261207T015800-final/core-low-concurrency-3.log) |
| Chromium 彙總與已知案例重跑 | PASS | 跨批次取得原有 11／11 項與新增 2／2 項通過。care paths、priority、simulation 三項串行重跑全通過，controller、demo、mixed、observation 另輪串行重跑也全通過。第一輪的失敗保留。 [已知案例](log/tests/20261207T015800-final/browser-targeted-serial.log) · [其餘重跑](log/tests/20261207T015800-final/browser-remaining-serial.log) |

兩項已知 Core 和三項已知 Chromium 案例都用未變更的斷言重跑成功。原版的逾時、503 及未觀測到步行畫面仍是已知的測試環境／時序敏感現象。A～G 收合時影響既有操作與測試的問題已在 Dashboard 修正，並用原本的 Browser Simulation 測試驗證。

### Experiment 1

| 執行 | 狀態 | 路徑 |
| --- | --- | --- |
| Pilot | PASS | [CSV](../exp/results/exp1/20261206T180910Z-pilot-be2de7/summary.csv) · [Log](log/exp/exp1-20261206T180910Z-pilot-be2de7/runner.log) |
| Formal | PASS | [CSV 和個別 Run](../exp/results/exp1/20261206T180938Z-formal-85f996/) · [Log](log/exp/exp1-20261206T180938Z-formal-85f996/runner.log) |

正式 3 Seed × 3 策略共九組。每個 Seed 的到院軌跡一致，使用三策略共用的角色規則與路徑時間。下表是各 Seed 指標的平均，時間為模擬秒。

| 策略 | P3/P4 平均 | P3/P4 最大值平均 | 緊急反應平均 | 緊急最大值平均 | 未完成任務 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Fixed-order | 12.94 | 31.83 | 11.52 | 14.08 | 7.67 |
| EAT | 13.07 | 32.75 | 11.78 | 13.92 | 7.67 |
| ECT | 13.01 | 32.75 | 11.77 | 13.83 | 7.33 |

Fixed-order 在本條件下的一般完成均值與緊急反應均值最低，ECT 的緊急最大值平均及未完成數略低。差異小，所以 Experiment 2 採用 Fixed-order。個別護理師利用率、實際指派次數、跨角色及 N06–08 一般任務占用均存於結果。Pilot 的 EAT 和 ECT 結果相同，正式執行在個別 Seed 出現差異。

### Experiment 2

| 執行 | 狀態 | 路徑 |
| --- | --- | --- |
| Pilot | PASS | [CSV](../exp/results/exp2/20261206T181046Z-pilot-fda468/summary.csv) · [Log](log/exp/exp2-20261206T181046Z-pilot-fda468/runner.log) |
| Formal | PASS | [CSV、Queue、LED timeline 與各 Run](../exp/results/exp2/20261206T181119Z-formal-b57756/) · [Log](log/exp/exp2-20261206T181119Z-formal-b57756/runner.log) |

三種負載各跑三組 Seed。下表是各 Seed 的均值。

| 指標 | Low | High | Burst |
| --- | ---: | ---: | ---: |
| 一般候診（模擬秒） | 4.23 | 54.63 | 30.17 |
| 峰值隊列 | 5.67 | 37.33 | 14.67 |
| 終點隊列 | 0 | 36.33 | 0 |
| 每模擬分鐘診療數 | 3.80 | 7.67 | 7.13 |
| 終點未完成任務 | 0.33 | 8.00 | 4.00 |
| 綠燈（模擬秒） | 291.83 | 3.00 | 148.00 |
| 黃燈（模擬秒） | 8.17 | 61.67 | 70.83 |
| 紅燈（模擬秒） | 0 | 235.33 | 81.17 |

Seed 43、77、103 的 Burst Recovery 為 107、122、68 模擬秒。High 在觀測結束仍積壓。LED 達紅燈不代表一定有急救床等待；各 Run 的 `critical_waiting`、`changed_ms`、LED 累積時間和實際狀態分開儲存。

Matplotlib 圖表驗證為 **PASS**。最終 Core 的四輪共 24 個案例，除 wall-clock 耗時外的彙總值與前輪一致。正式到院軌跡也和 12 月 6 日歷史實驗一致。核對到 628 筆急救床等待樣本全為 RED。16 張 PNG 的格式與解析度已讀回驗證。歷史 CSV 已另行重繪，舊 SVG 和 Gnuplot 產物仍在原路徑。 [產物核對](log/exp/20261207T021243-artifact-verification/check.log) · [派工 PNG](../exp/results/exp1/20261206T180938Z-formal-85f996/analysis-20261206T181038Z-63f32f/dispatch.png) · [隊列 PNG](../exp/results/exp2/20261206T181119Z-formal-b57756/analysis-20261206T181232Z-718c8b/queues.png) · [LED PNG](../exp/results/exp2/20261206T181119Z-formal-b57756/analysis-20261206T181232Z-718c8b/congestion.png)

### 變更檔案與重現

- `rpi/scheduler.c`、`rpi/congestion.h` 實作角色派工、共用路徑計時、固定及實際時計量、到院開關、Scenario H 和擁塞判斷。
- `rpi/led.c`、`rpi/led.h`、`rpi/main.c`、`rpi/core.h`、`rpi/Makefile` 提供獨立 LED worker、GPIO Build、Mock 和 Hardware Test；原 keypad 和按鈕 driver 仍沿用。
- `server/app.py` 接上控制命令及 C Core 的 LED 狀態。`web/dashboard.html`、`dashboard.js`、`dashboard.css`、`case-view.js` 提供收合、場景操作及提示。
- `exp/common/`、兩份 `role-aware.json`、`exp/requirements.txt` 補上實驗與 Matplotlib。`tests/test_congestion.py`、`tests/congestion_test.c`、`tests/browser_congestion.py` 驗證新行為。

```bash
make -B -C rpi
.venv/bin/python -m pip install -r server/requirements.txt -r exp/requirements.txt
.venv/bin/python -m pip install playwright==1.65.3
.venv/bin/python -m playwright install chromium
.venv/bin/python -m unittest discover -s tests -v
.venv/bin/python tests/run_browser.py
PYTHONPATH=tests .venv/bin/python -m unittest -v test_congestion test_experiment test_keypad
.venv/bin/python tests/run_browser.py browser_congestion.py browser_case_view.py
ER_LED_MODE=mock ./rpi/er-core --led-test
.venv/bin/python exp/exp1/run.py --pilot --config exp/exp1/role-aware.json
.venv/bin/python exp/exp1/run.py --config exp/exp1/role-aware.json
.venv/bin/python exp/exp2/run.py --pilot --config exp/exp2/role-aware.json
.venv/bin/python exp/exp2/run.py --config exp/exp2/role-aware.json
.venv/bin/python exp/exp1/analyze.py exp/results/exp1/20261206T180938Z-formal-85f996
.venv/bin/python exp/exp2/analyze.py exp/results/exp2/20261206T181119Z-formal-b57756
```

若要從保留的修改前版本重現本輪已知案例，可在專案根目錄使用以下指令。

```bash
repo="$PWD"
before=$(mktemp -d)
git archive baseline-original | tar -x -C "$before"
(
  cd "$before"
  git apply "$repo/verification/log/tests/20261207T014951-before/source.diff"
  cp "$repo/verification/log/tests/20261207T015832-before-isolated/case-view.before.js" web/case-view.js
  make -B -C rpi
  PYTHONPATH=tests "$repo/.venv/bin/python" -m unittest -v \
    test_demo.DemoTest.test_all_trolleys_in_use_until_return_and_started_work_is_protected \
    test_demo.DemoTest.test_staff_takeover_freezes_auto_work_but_allows_manual_actions
)
.venv/bin/python tests/run_browser.py --root "$before" \
  browser_care_paths.py browser_priority.py browser_simulation.py
```

完整 PC 與 Pi 啟動流程見 [New Features](../README.md#new-features新增功能)。實體接線與長時間 Pi 運轉仍為 **NOT RUN**。

---

## 2026-12-06 歷史驗證

## 環境與版本

2026-12-06（Asia/Taipei），VMware、Ubuntu 24.04.3 LTS、Linux 6.8.0-90-generic、GCC 13.3.0、Python 3.12.3、Playwright 1.65.3 搭配 Chromium Headless Shell 159.0.8154.6、Gnuplot 6.0。C Core 使用 Makefile 的 Release `-O2` 與嚴格警告設定編譯。

Baseline 為 `dfefa4efb8a176f6e90047424497683194667df3`（`baseline-original`，與 `main` 的 HEAD 相同）。Baseline 從 Tag 匯出到獨立暫存目錄。修改後的測試與實驗使用同一 HEAD 加上工作目錄變更；各實驗的 `run.json` 保存 Git 基準、已追蹤檔案的工作差異雜湊與 Core 執行檔雜湊。測試使用獨立的本機埠與新建程序。上一輪報告曾引用 `verification/logs/vm_baseline_test.log` 的 52 項通過紀錄。該目錄在本輪工作開始前已不在工作樹中，本次原版重跑結果見下表。

## Baseline、Regression 與新增功能

| 項目 | 狀態 | 證據 |
| --- | --- | --- |
| 首次隔離環境執行 | BLOCKED | GCC 編譯成功，整合測試建立 socket 時收到 `PermissionError`，測試程序 exit 1。改用 VM 本機權限重跑。 [日誌](log/tests/baseline-20261206T224910.log) |
| 原版 C Core 編譯 | PASS | `make -B -C rpi` exit 0。 [日誌](log/tests/baseline-vm-20261206T224946.log) |
| 本次原版 Unit / Integration | FAIL | 52 項，49 通過、2 failures、1 error，exit 1。詳細原因見下段。 [日誌](log/tests/baseline-vm-20261206T224946.log) |
| 修改後 C Core 編譯 | PASS | `make -B -C rpi` exit 0。 [日誌](log/tests/regression-20261206T225631.log) |
| Original / EAT / ECT | PASS | 同一份到院需求，三種策略完成指定步進、容量相同，並核對 Original、EAT、ECT 的檢傷派工序列。 [日誌](log/tests/extension-core-20261206T225631.log) |
| 原有測試檔與語法檢查 | PASS | 原有測試與 Tag 的 diff 為空。Python 編譯、三個改動的 JavaScript 模組語法、Git 差異檢查均 exit 0。 [日誌](log/tests/static-20261206T230355.log) |
| 場景重設壓力測試 | PASS | 60 次重設與暫停／啟動，另有連續 TCP 輪詢及定期注入救護車與同時求助。Core instance 持續一致，手機工作階段保留。 [日誌](log/tests/extension-core-20261206T225631.log) |

本次 Baseline 的 `test_review_can_pause_an_ordinary_consultation_and_resume_it` 收到缺少 `staff` 的快照，`test_rounds_overdue_backup_nurse_and_primary_bedside_review` 收到 HTTP 503，`test_staff_takeover_freezes_auto_work_but_allows_manual_actions` 等候狀態逾時。單次失敗仍保留在原始紀錄中。60 次壓力測試期間未重現曾通報的 Core segmentation fault。

### 原有測試回歸

原有 C／HTTP／WebSocket 整合測試首次修改後執行為 **FAIL**，51 項中 46 通過、5 失敗，exit 1。Keypad 測試 **PASS**，1 項，exit 0。修改版配對重跑通過三個推床及 ER 案例。原版配對重跑也出現 SOS 預期排隊卻已派工的失敗。 `test_staff_takeover_freezes_auto_work_but_allows_manual_actions` 在原版及第一次修改版都發生狀態逾時。 [第一次修改版日誌](log/tests/regression-20261206T225631.log) · [配對重跑](log/tests/targeted-core-paired-20261206T230528.log)

混合負載驗證實際捕捉到 S06 已完成交接，空車回收在搶占暫停時仍沿用 S06 病患 ID，與新轉送同時出現在清單。修正後在回收轉為停車時清除病患及救援報告關聯，保留推床、停放位置、原任務 ID 和安全搶占流程。 [修正前診斷](log/tests/transport-diagnostic-20261206T230829.log)

最終 Core Release rebuild 為 **PASS**，exit 0，執行檔 SHA-256 為 `1fb713cf6bbcf7d2504908871b341e347f2fbab651f23619f3489d34968190f1`。曾嘗試在同一 Python 程序用執行緒分組跑 unittest，因測試類別的共用狀態互相覆寫而中止。該輪為 **BLOCKED**，不併入迴歸統計。改為每組獨立 Python 程序、獨立測試 C Core 與 FastAPI。 [最終編譯](log/tests/final-build-20261206T231001.log) · [中止的執行緒分組](log/tests/regression-final-20261206T231029-1.log)

| 最終 Core 分組回歸 | 狀態 | 結果與證據 |
| --- | --- | --- |
| 第 1 組 | PASS | 13 項原有整合測試通過，exit 0。 [日誌](log/tests/regression-process-20261206T231128-1.log) |
| 第 2 組 | FAIL | 13 項中 12 通過。人力與推床飽和案例預期第二次 SOS 為待派工，但實際已指派，exit 1。原版配對重跑同樣失敗。 [日誌](log/tests/regression-process-20261206T231128-2.log) |
| 第 3 組 | PASS | 13 項原有整合測試及 1 項 Keypad 通過，exit 0。含修正後的混合負載、並行資源與轉送檢查。 [日誌](log/tests/regression-process-20261206T231128-3.log) |
| 第 4 組 | FAIL | 14 項中 13 通過。暫停後人工接管案例等候 Dashboard 狀態逾時，exit 1。原版全套執行也有同一項失敗。 [日誌](log/tests/regression-process-20261206T231128-4.log) |
| 最終派工及 Reset Stress | PASS | 第 4 組中的兩項新增測試都通過。60 次重設期間無 Core 重啟或 segmentation fault。 [日誌](log/tests/regression-process-20261206T231128-4.log) |

最終版本的原有 Core／Keypad 測試為 50 通過、2 失敗，另有 2 項新增 Core 測試通過。

### Chromium

原版獨立服務日誌為 [A](log/tests/baseline-browser-a-20261206T225631.log)、[B](log/tests/baseline-browser-b-20261206T225631.log)、[C](log/tests/baseline-browser-c-20261206T225631.log)。最終 Release 日誌為 [A](log/tests/regression-browser-final-a-20261206T231049.log)、[B](log/tests/regression-browser-final-b-20261206T231049.log) 與 [重跑](log/tests/regression-browser-final-retry-20261206T231435.log)。單項 PASS 的 exit code 為 0，FAIL 為 1。

| Chromium 測試 | 原版 | 最終版本 | 觀察 |
| --- | --- | --- | --- |
| `browser_care_paths.py` | FAIL | FAIL | 原版暫停時兩方到站狀態不符合預期。最終組遇到返站改道座標差超過門檻，重跑遇到急救轉送已進入非預期狀態。較早的修改版曾通過。 |
| `browser_controller.py` | FAIL | PASS（重跑） | 原版與最終第一輪均錯過救護車抵達動畫的 `data-arriving=true`；最終單項重跑通過。 |
| `browser_demo.py` | PASS | PASS | 病患與醫護操作、看診與重新整理。 |
| `browser_mixed.py` | PASS | PASS | P/S 分類、手機求助與模擬暫停／恢復。 |
| `browser_observation.py` | PASS | PASS | 巡房、複診與醫師返回診間。 |
| `browser_priority.py` | FAIL | FAIL | 兩版均在同一行失敗，緊急任務接受時的 `from_return` 與轉向來源未符合測試預期。 |
| `browser_rescue.py` | PASS | PASS | 急救、手術、轉送、交接與手機操作。 |
| `browser_schedule.py` | PASS | PASS | 三種候診表、Aging 與窄螢幕。 |
| `browser_simulation.py` | FAIL | FAIL | 兩版都曾在要求 `walking` 時已呈現 `at_door`，較早的修改版通過。 |
| `browser_transport.py` | FAIL | PASS | 原版取床路段的推床方向與預期 east 不符。最終版通過兩張推床、等候、重整與重連。 |
| `browser_waiting.py` | PASS | PASS | 候診位置、推床用盡與轉送重連。 |
| `browser_case_view.py` | NOT RUN | PASS | 人物點擊及搜尋、關聯高亮、相機切換、同場景重連、重設清除、事件跳轉、搶占、ER 預留、HUD 與死神目標。 |

原版獨立執行為 6 通過、5 失敗。最終版含重跑為 8 個原有項目通過、3 項失敗，新 Case View 另外通過。原版同樣出現這三個仍失敗的案例。


## 實驗執行

| 項目 | 狀態 | 結果與證據 |
| --- | --- | --- |
| Experiment 1 Pilot | PASS | Seed 31，三種策略全部 exit 0。 [CSV](../exp/results/exp1/20261206T151037Z-pilot-333b0e/summary.csv) · [日誌](log/exp/exp1-20261206T151037Z-pilot-333b0e.log) |
| Experiment 1 正式與統計圖 | PASS | 3 Seed × 3 策略全部完成，逐 Seed 的到院軌跡雜湊一致。 [CSV](../exp/results/exp1/20261206T151105Z-formal-f89580/summary.csv) · [圖表](../exp/results/exp1/20261206T151105Z-formal-f89580/analysis-20261206T151418Z-82bdb5/metrics.svg) · [日誌](log/exp/exp1-20261206T151105Z-formal-f89580.log) |
| Experiment 2 Pilot | PASS | Seed 31，Low／High／Burst 的病患隊列峰值為 6／32／15。 [CSV](../exp/results/exp2/20261206T151037Z-pilot-0d0d9e/summary.csv) · [日誌](log/exp/exp2-20261206T151037Z-pilot-0d0d9e.log) |
| 實驗輸出及重現性核對 | PASS | 最終 Core 重跑 24 組，核對每秒取樣、軌跡雜湊、執行檔與 SVG。四份 Pilot／正式 summary.csv 與修正空推床前的結果逐位元相同。 [最終核對](log/exp/final-artifacts-20261206T231417.log) · [先前核對](log/exp/artifacts-20261206T230623.log) |
| Experiment 2 正式與統計圖 | PASS | Original，3 Seed × 3 負載全部完成，所有 Burst Run 在觀測期內恢復。 [CSV](../exp/results/exp2/20261206T151110Z-formal-9d39da/summary.csv) · [圖表](../exp/results/exp2/20261206T151110Z-formal-9d39da/analysis-20261206T151420Z-80531e/metrics.svg) · [日誌](log/exp/exp2-20261206T151110Z-formal-9d39da.log) |

Experiment 1 的 P3/P4 平均完成時間（各 Seed 平均的平均）為 Original 11.83 秒、EAT 11.91 秒、ECT 11.91 秒。最慢一件任務分別為 24、30、30 秒。P0/P1 反應時間平均為 11.42、11.56、11.56 秒，三策略觀察到的最大值均為 15.25 秒。Original 平均完成 80.67 件、未完成 6.33 件。EAT／ECT 平均完成 80.33 件、未完成 6.67 件。這組條件保留 Original 作為 Experiment 2 策略。ECT 與 EAT 的差異主要是檢傷的並行抵達約束，多數下游階段的估計時間對同任務候選人相同。

| Experiment 2（3 Seed 平均） | Low | High | Burst |
| --- | ---: | ---: | ---: |
| 一般候診平均（模擬秒） | 4.39 | 54.72 | 31.60 |
| 各輪病患隊列峰值的平均 | 5.67 | 36.67 | 14.00 |
| 結束時病患隊列 | 0.00 | 36.67 | 0.00 |
| 每分鐘完成診療 | 3.80 | 7.73 | 7.20 |
| 未完成任務 | 0.33 | 8.33 | 2.67 |
| 醫師使用率 | 29.7% | 71.7% | 58.9% |
| 急救床使用率 | 20.0% | 69.4% | 35.0% |

High 的診療吞吐量增加，300 秒結束時仍累積明顯候診需求，三組一般診間隊列分別剩下 33、35、35 人，是觀測到的主要瓶頸。Burst 從第 100 秒回到低負載後，三組恢復時間分別為 124、107、66 秒，仍有少量未完成護理任務。這組資料反映短期擁塞與持續積壓的差異，適用於後續 LED 閾值探索。

## 重現指令

在 repo 根目錄安裝相依套件並編譯。保留同一編譯條件及預設的測試計時設定。Runner 與 Browser Harness 會管理自己的 C Core、FastAPI 程序與本機埠。

```bash
sudo apt install git build-essential python3 python3-venv gnuplot
python3 -m venv .venv
.venv/bin/python -m pip install -r server/requirements.txt
.venv/bin/python -m pip install playwright==1.65.3
.venv/bin/python -m playwright install chromium

repo="$PWD"
baseline_dir=$(mktemp -d)
git archive baseline-original | tar -x -C "$baseline_dir"
(
  cd "$baseline_dir"
  make -B -C rpi
  "$repo/.venv/bin/python" -m unittest discover -s tests -v
)
.venv/bin/python tests/run_browser.py --root "$baseline_dir"

make -B -C rpi
ER_NURSE_STRATEGY=original ER_EXPERIMENT=0 .venv/bin/python -m unittest discover -s tests -p test_demo.py -v
.venv/bin/python -m unittest discover -s tests -p test_keypad.py -v
.venv/bin/python -m unittest discover -s tests -p test_experiment.py -v
.venv/bin/python tests/run_browser.py
# 只跑新增的 Case View 驗證
.venv/bin/python tests/run_browser.py browser_case_view.py

.venv/bin/python exp/exp1/run.py --pilot --config exp/exp1/config.json
.venv/bin/python exp/exp1/run.py --config exp/exp1/config.json
.venv/bin/python exp/exp2/run.py --pilot --config exp/exp2/config.json
.venv/bin/python exp/exp2/run.py --config exp/exp2/config.json
for run in exp/results/exp1/*; do
  [ -f "$run/summary.csv" ] && .venv/bin/python exp/exp1/analyze.py "$run"
done
for run in exp/results/exp2/*; do
  [ -f "$run/summary.csv" ] && .venv/bin/python exp/exp2/analyze.py "$run"
done
```

正式結果可直接用以下指令讀取。

```bash
cat exp/results/exp1/20261206T151105Z-formal-f89580/summary.csv
cat exp/results/exp2/20261206T151110Z-formal-9d39da/summary.csv
xdg-open exp/results/exp1/20261206T151105Z-formal-f89580/analysis-20261206T151418Z-82bdb5/metrics.svg
xdg-open exp/results/exp2/20261206T151110Z-formal-9d39da/analysis-20261206T151420Z-80531e/metrics.svg
```

## 變更與未驗證項目

- `rpi/scheduler.c` 增加 P3/P4 人選策略、實驗用固定步進與軌跡注入，以及供 Dashboard 去重的事件 ID。
- `web/` 沿用既有平面圖與後端資料，新增人物追蹤、相機、事件提示與 HUD。
- `exp/` 保存兩項實驗的設定、樣本、統計及圖表。所有執行 Log 另存於 `verification/log/`。
- `tests/` 加入與既有 unittest 和 Playwright 結構相容的驗證，保留原有測試內容。
- Raspberry Pi 實體 GPIO、按鈕與 LED 整合為 **NOT RUN**。本次實驗在 Ubuntu VM 使用固定模擬時鐘，其結果可比較排程與負載，未測量實機硬體延遲。
