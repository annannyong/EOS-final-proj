# ER Command 交接與驗收

在 `main` 以 `79970f3` 為基準增量開發，保留原本 A～H、九個情境控制、GPIO、TCP、排程及歷史實驗。只有 Scheduler Thread 可以更改任務與所有權。切換展示視角不送初始化命令。只對病患 Gateway 明確開啟 Tunnel。禁止強推，提交前逐檔檢查。

## Master Task Checklist

| 工作 | 狀態與證據 |
| --- | --- |
| Repository Audit | 完成。確認兩個 remote、原始分支、路由、原有實作與測試。基線 85 項中 23 項在高負載下逾時，原版隔離重跑通過。 |
| 救護車接續 | `b2e02ee` 已驗證 Auto、人工、入口位置及原推床，新增情境 6 驗證 ER 滿載，保留原車、替補護理師走到入口才接人。 |
| Emergency Preemption | `b2e02ee` 已驗證情境 4 真實暖機、等待 0／2／3 秒按鈴、停車、暫停、恢復及結案。 |
| Developer Mode | 已保留。原版 Case View、demo 瀏覽器測試通過，待完整回歸。 |
| 八個 Presentation View | `9d7eaa7` 已驗證依序切換八個視角保持模擬，與原有九個預設情境分開。 |
| EOS Overlay | 已驗證地圖、路徑、載人保護、停車與恢復。已整合領單成功與拒絕事件。 |
| Patient | `b0af702` 已驗證個人地圖、暱稱、病歷、通知與 SOS，見 `browser_players.py`。 |
| Staff 三模式／醫師自動 | 已驗證 Auto、Assisted、Manual、正式展示醫師觀察、互斥領單、版本與任務租約、15 秒失聯轉 Auto。舊手動場景仍可操作。 |
| Tunnel／Gateway | 本機權限、隔離、8 人掛號及 SOS、WS、限流通過。以臨時憑證在 loopback 實測 HTTPS 與 WSS，8 組掛號及 SOS 共 0.24 秒，斷線時 client 曾記錄 EOF。官方 cloudflared 已連至台北節點，公開 DNS 回傳 NXDOMAIN，外網 HTTPS／WSS 待驗證。 |
| 雙 QR | 本機驗證 LAN、Public SVG、替換及過期，待外網掃碼。 |
| Core／Integration／Concurrency／Browser | 分階段執行中，須重跑完整套件。 |
| 重複實驗 | 已重複停車搶占、Gateway 隔離、領單與重新接管。 |
| README／整潔／最終報告 | 待驗收後增補原章節，排除暫存檔、憑證、建置產物與 Log。 |
| Commit／origin／upstream | 已讀回兩個 main 同步到 `469a86a`，包含 `b0af702`。Staff 待完整回歸後同步。 |
| 實體硬體 | VM 已完成 libgpiod 編譯。無實體 Pi、手機，待人工驗收。 |

## 接續方式

使用既有 `.venv`，先 `make -C rpi`，兩個終端分別執行 `ER_DEMO=1 ./rpi/er-core` 與 `ER_DEMO=1 .venv/bin/python -m uvicorn server.app:app --host 0.0.0.0 --port 3000`。若需要，設定 `ER_PATIENT_URL` 為手機可達的 LAN 掛號網址。第三個終端選用 `.venv/bin/python -m server.tunnel`，沿用 Server 連線環境與執行帳號。只使用通過健康檢查的網址，Ctrl+C 關閉。

執行 `.venv/bin/python -m unittest discover -s tests -v` 及 `.venv/bin/python tests/run_browser.py`。VM 暫存 Chromium 可設 `PLAYWRIGHT_BROWSERS_PATH=/tmp/er-browser`。聚焦測試可用 `PYTHONPATH=tests:. .venv/bin/python -m unittest -v test_final_demo test_players test_public`。本次新增 `test_players.py` 四項及 `browser_players.py` 手機三端流程通過。完整回歸進行中，待隔離重跑混合負載、留觀與觀眾端控制器測試。無須重做既有實驗或覆蓋歷史紀錄。每次同步前 fetch 兩端並確認為快轉，推送後讀回兩端 main。
