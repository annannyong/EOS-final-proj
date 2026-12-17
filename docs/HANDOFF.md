# ER Command 交接與驗收

在 `main` 以 `79970f3` 為基準增量開發，保留原本 A～H、九個情境控制、GPIO、TCP、排程及歷史實驗。只有 Scheduler Thread 可以更改任務與所有權。切換展示視角不送初始化命令。只對病患 Gateway 明確開啟 Tunnel。禁止強推，提交前逐檔檢查。

## Master Task Checklist

| 工作 | 狀態與證據 |
| --- | --- |
| Repository Audit | 完成。確認兩個 remote、原始分支、路由、原有實作與測試。基線 85 項中有 23 個測試方法曾失敗或逾時，原版隔離重跑通過。 |
| 救護車接續 | `b2e02ee` 已驗證 Auto、人工、入口位置及原推床，新增情境 6 驗證 ER 滿載，保留原車、替補護理師走到入口才接人。 |
| Emergency Preemption | `b2e02ee` 已驗證情境 4 真實暖機、等待 0／2／3 秒以按鈴或手機 SOS 觸發、停車、暫停、恢復及結案。 |
| Developer Mode | 已保留。已修正舊模擬開啟控制器後觀眾端看不到角色的問題。Case View、控制器及正式展示隱藏規則均通過。 |
| 八個 Presentation View | `9d7eaa7` 已驗證依序切換八個視角保持模擬，與原有九個預設情境分開。 |
| EOS Overlay | 已驗證地圖、路徑、載人保護、停車與恢復。已整合領單成功與拒絕事件。 |
| Patient | `b0af702` 已驗證個人地圖、暱稱、病歷、通知與 SOS，見 `browser_players.py`。 |
| Staff 三模式／醫師自動 | `e939bca` 已驗證 Auto、Assisted、Manual、正式展示醫師觀察、互斥領單、版本與任務租約、15 秒失聯轉 Auto。舊手動場景仍可操作。 |
| Tunnel／Gateway | 本機權限、隔離、8 人掛號及 SOS、WS、限流通過。以臨時憑證在 loopback 實測 HTTPS 與 WSS，8 組掛號及 SOS 共 0.24 秒，斷線時 client 曾記錄 EOF。早期公開 DNS 回傳 NXDOMAIN。稍後以官方 cloudflared 實測兩次公開 HTTPS、5 個並行 Session 掛號及 SOS、WSS、行動版 Chromium 重連、管理路由拒絕，均通過。 |
| 雙 QR | 本機驗證 LAN、Public SVG、替換及過期。修正 TIME_WAIT 導致的立即重啟失敗。實際取得兩個不同外網網址並核對兩份 QR，關閉後 LAN 與原模擬仍正常。實機掃碼待驗收。 |
| Core／Integration／Concurrency／Browser | 93 個測試方法分批通過。完整執行時 88 項中 3 項遇到離線或 503，含斷線復原的 4 項隔離重跑通過。另補跑 4 項 Staff 與 1 項滿床轉送。Chromium 16 支中 15 支首輪通過，控制器修正後重跑通過。 |
| 重複實驗 | 已重複停車搶占、Gateway 隔離、領單與重新接管。 |
| README／整潔／最終報告 | 已增補原章節，逐檔檢查，排除暫存檔、憑證、建置產物與 Log。最終驗收見下方。 |
| Commit／origin／upstream | 完成。兩端先後同步到 `9d7eaa7`、`469a86a`、`b1d0c84`。最後的程式版本包含 `e939bca` 護理師控制及觀眾端、Tunnel 修正。 |
| 實體硬體 | VM 已完成 libgpiod 編譯及 mock LED 綠、黃、紅、關閉。無實體 Pi、手機，待人工驗收。 |

## 接續方式

使用既有 `.venv`，先 `make -C rpi`，兩個終端分別執行 `ER_DEMO=1 ./rpi/er-core` 與 `ER_DEMO=1 .venv/bin/python -m uvicorn server.app:app --host 0.0.0.0 --port 3000`。若需要，設定 `ER_PATIENT_URL` 為手機可達的 LAN 掛號網址。第三個終端選用 `.venv/bin/python -m server.tunnel`，沿用 Server 連線環境與執行帳號。只使用通過健康檢查的網址，Ctrl+C 關閉。

執行 `.venv/bin/python -m unittest discover -s tests -v` 及 `.venv/bin/python tests/run_browser.py`。VM 暫存 Chromium 可設 `PLAYWRIGHT_BROWSERS_PATH=/tmp/er-browser`。聚焦測試可用 `PYTHONPATH=tests:. .venv/bin/python -m unittest -v test_final_demo test_players test_public`。避免在 VM 高負載下同時跑多套 Chromium 和整合測試。無須重做既有實驗或覆蓋歷史紀錄。

## 最終驗收

八個視角與九組情境的對照見 [README](../README.md#期末展示模式)。`browser_views.py` 比對換頁前後的場次、床位、推床、任務、時鐘，並追蹤搶占、原車接續與保護。`test_final_demo.py` 驗證全部情境準備及重播。`test_presentation.py` 保留 A～H、Aging、負載與急救優先權驗收。`test_players.py` 驗證控制與領單衝突、逾時、撤銷、舊操作、失聯和載人轉送，`browser_players.py` 驗證三端同步與個人頁籤。`test_public.py` 在本機驗證允許的路由、病患隔離、限流及 QR，不會開啟公網。

外網測試需另行明確啟動。使用相同環境連到同一個 Core，僅允許病患應用監聽 loopback 3001。公開 DNS 曾延遲，請等健康檢查通過。新網址使用獨立 Cookie，無法跨網域取回原病例。正式驗收前用現場手機分別掃描 Public 與 LAN，檢查語音、WebSocket 重連與不同 Session。按照 [實機指令](final-demo.md#展示前準備) 驗證 Pi 與 PC 的 TCP、實體按鈴、鍵盤、救護車、彩蛋、蜂鳴器、三色燈及三端同步。操作只使用虛構病歷。

已用一般快轉將程式版本 `b1d0c84f4e4d5323b1a5059e4ad66e09f5e37565` 推至 `lattalab/EOS-final-proj` 及 `annannyong/EOS-final-proj` 的 `main`，兩端讀回一致。後續交接紀錄只更新本文件。驗收產生的暫存憑證、網址、建置檔及測試 Log 均未提交，公開 Tunnel 已關閉。

最後的版本與同步狀態以 `git rev-parse HEAD origin/main upstream/main` 和兩端 `git ls-remote` 為準。每次同步前 fetch 兩端並確認可快轉。
