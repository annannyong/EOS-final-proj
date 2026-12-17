import asyncio
import json
import os
import re
import secrets
import time
import unicodedata
from contextlib import asynccontextmanager, suppress
from contextvars import ContextVar
from functools import lru_cache
from io import BytesIO
from pathlib import Path
from typing import Literal
from urllib.parse import urlsplit

from fastapi import FastAPI, HTTPException, Request, WebSocket, WebSocketDisconnect
from fastapi.responses import FileResponse, JSONResponse, RedirectResponse, Response
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field
import qrcode
from qrcode.image.svg import SvgPathImage
from starlette.middleware.sessions import SessionMiddleware

WEB = Path(__file__).resolve().parents[1] / "web"
HOST = os.getenv("ER_CORE_HOST", "127.0.0.1")
PORT = int(os.getenv("ER_CORE_PORT", "7100"))
CORE_KEY = os.getenv("ER_CORE_KEY", "")
TUNNEL_FILE = Path(os.getenv("XDG_RUNTIME_DIR") or Path.home() / ".cache") / "er-command" / "public-url"
PATIENT_URL = os.getenv("ER_PATIENT_URL", "")
DEMO = os.getenv("ER_DEMO") == "1"
STAFF_USER = os.getenv("ER_STAFF_USER", "er")
STAFF_PASSWORD = os.getenv("ER_STAFF_PASSWORD", "er-demo" if DEMO else "")
NURSES = {f"N{i:02}" for i in range(1, 10)}
DOCTORS = {f"D{i:02}" for i in range(1, 4)}
SPECIALISTS = {f"D{i:02}" for i in range(4, 7)}
VISIT_ROLES = DOCTORS | SPECIALISTS
ROLES = NURSES | DOCTORS | SPECIALISTS
request_instance: ContextVar[str | None] = ContextVar("request_instance", default=None)
ERRORS = {
    "invalid": "資料格式不正確。",
    "registration_closed": "本場已暫停掛號，既有病患仍可查看進度與求助。",
    "resource_busy": "無法停用正在使用或已預留的資源。",
    "protected_required": "請等護理師開始推送病患，或急救／手術支援就緒，再觸發此情境。",
    "observation_required": "目前沒有符合此情境的留觀病患或資源狀態。",
    "unsafe_reset": "有病患正在轉送或接受無法安全中斷的照護。請繼續運行至交接完成再重設。",
    "capacity": "目前已達展示容量上限。",
    "presentation_active": "請使用情境面板重新展示，或在進階設定結束展示。",
    "demo_confirm": "目前仍在展示或已有手機病例，請先確認要清除這場展示資料。",
    "demo_not_ready": "展示條件尚未成立，請查看待準備事項。",
    "presentation_cases": "目前沒有適合此事件的模擬病患。請等待現有照護結束或手動掛號。",
    "not_found": "找不到這筆案件或任務。",
    "controller_disabled": "C Core 未開啟展示控制。請以 ER_DEMO=1 啟動核心。",
    "closed": "案件已結束。",
    "assignment": "任務或診間已變更，請依最新指派操作。",
    "transition": "目前無法執行這一步，請依最新進度操作。",
    "location": "所選病患目前不在求助地點。",
    "active_aid": "這位病患已有進行中的求助任務。",
}


async def exchange(*parts):
    reader, writer = await asyncio.open_connection(HOST, PORT, limit=1048576)
    try:
        fields = (CORE_KEY, *parts) if CORE_KEY else parts
        writer.write(("\t".join(map(str, fields)) + "\n").encode())
        await writer.drain()
        return json.loads(await reader.readline())
    finally:
        writer.close()


async def core(*parts):
    instance = request_instance.get()
    if instance and parts[0] != "STATE":
        parts = ("EPOCH", instance, *parts)
    try:
        result = await asyncio.wait_for(exchange(*parts), timeout=2)
    except (OSError, TimeoutError, ValueError) as error:
        raise HTTPException(503, "RPi 連線中斷，操作尚未確認。") from error
    if "error" in result:
        code = result["error"]
        if code == "key":
            raise HTTPException(503, "RPi 連線金鑰不符，操作尚未確認。")
        raise HTTPException(409, ERRORS.get(code, ERRORS["invalid"]))
    return result


class Feed:
    def __init__(self):
        self.state = None
        self.changed = asyncio.Condition()
        self.sequence = 0

    async def poll(self):
        while True:
            try:
                state = await core("STATE")
            except HTTPException:
                state = None
            async with self.changed:
                self.state = state
                self.sequence += 1
                self.changed.notify_all()
            await asyncio.sleep(0.25)


@asynccontextmanager
async def lifespan(app):
    feed = Feed()
    app.state.feed = feed
    poller = asyncio.create_task(feed.poll())
    yield
    poller.cancel()
    with suppress(asyncio.CancelledError):
        await poller


app = FastAPI(title="ER Command", lifespan=lifespan)
app.add_middleware(
    SessionMiddleware,
    secret_key=os.getenv("ER_SESSION_KEY") or secrets.token_hex(32),
    session_cookie="er_session",
    same_site="strict",
    https_only=os.getenv("ER_COOKIE_SECURE") == "1",
    max_age=60 * 60 * 24 * 7,
)
app.mount("/assets", StaticFiles(directory=WEB), name="assets")


@app.middleware("http")
async def fence_demo_requests(request: Request, call_next):
    instance = request.headers.get("X-ER-Instance") if request.method == "POST" else None
    if instance and not re.fullmatch(r"\d{1,22}-\d{1,20}", instance):
        return JSONResponse({"detail": ERRORS["invalid"]}, status_code=422)
    token = request_instance.set(instance)
    try:
        return await call_next(request)
    finally:
        request_instance.reset(token)


class Login(BaseModel):
    username: str = Field(max_length=100)
    password: str = Field(max_length=200)


def display_name(value):
    value = unicodedata.normalize("NFKC", value).strip()
    if len(value) > 16 or len(value.encode()) > 63 or any(
            not (char.isalnum() or char in " _-·") for char in value):
        raise HTTPException(422, "暱稱限 16 字，可用中英文、數字、空格、底線、連字號或間隔號。")
    return value


class Registration(BaseModel):
    display_id: str = Field(default="", max_length=16)
    symptoms: str = Field(min_length=1, max_length=120)
    location: Literal["A"]


class RoleAction(BaseModel):
    role: str = Field(max_length=3)


class Access(BaseModel):
    instance: str = Field(pattern=r"^\d+-\d+$", max_length=64)
    registration: bool
    guests: bool


class Player(RoleAction):
    instance: str = Field(pattern=r"^\d+-\d+$", max_length=64)
    action: Literal["Auto", "Assisted", "Manual", "heartbeat", "claim", "confirm"]
    version: int = Field(ge=0, le=2147483647)
    display_id: str = Field(default="", max_length=16)
    target: int = Field(default=0, ge=0, le=2147483647)
    lease: int = Field(default=0, ge=0, le=2147483647)
    phase: str = Field(default="", pattern="^[a-z_]{0,24}$")
    destination: str = Field(default="", pattern="^[A-Z0-9]{0,10}$")


class TaskAction(RoleAction):
    instance: str = Field(pattern=r"^\d+-\d+$", max_length=64)
    lease: int = Field(gt=0)
    action: Literal["accept", "arrive", "link", "complete", "pickup", "deliver", "takeover"]
    patient: int = Field(default=0, ge=0)
    level: int = Field(default=0, ge=0, le=5)
    needs_bed: bool = False
    needs_stretcher: bool = False
    needs_er: bool = False
    assessment: Literal["none", "stable", "mild", "review", "critical"] = "none"


class TriageStart(RoleAction):
    instance: str = Field(pattern=r"^\d+-\d+$", max_length=64)


class Visit(RoleAction):
    action: Literal["start", "finish", "takeover"]
    outcome: Literal["leave", "bed", "resume", "surgery"] = "leave"
    surgery_urgency: int = Field(default=2, ge=1, le=3)


class Review(RoleAction):
    instance: str = Field(pattern=r"^\d+-\d+$", max_length=64)
    lease: int = Field(gt=0)
    review_id: int = Field(gt=0)
    action: Literal["accept", "arrive", "start", "finish", "takeover"]
    outcome: Literal["continue", "adjust", "rescue", "discharge"] = "continue"


class CareSettings(BaseModel):
    round_interval: int = Field(ge=1, le=3600)
    round_min: int = Field(ge=1, le=3600)
    round_max: int = Field(ge=1, le=3600)
    observation_min: int = Field(ge=1, le=3600)
    observation_max: int = Field(ge=1, le=3600)
    postoperative_min: int = Field(ge=1, le=3600)
    postoperative_max: int = Field(ge=1, le=3600)
    abnormal_rate: int = Field(ge=0, le=100)
    surgery_rate: int = Field(ge=0, le=100)


class CareDemo(BaseModel):
    event: Literal["review", "crisis", "postoperative", "busy_consultation", "busy_surgery", "full_er", "rounds", "carts"]
    patient: int = Field(default=0, ge=0)


class Demo(BaseModel):
    scenario: Literal["consult", "routine", "preempt", "transport"]


class Simulation(BaseModel):
    action: Literal["reset", "start", "pause", "configure", "event", "aging", "arrivals", "congestion"]
    seed: int = Field(default=42, ge=1, le=2147483647)
    initial: int = Field(default=15, ge=5, le=30)
    interval: int = Field(default=8, ge=2, le=30)
    speed: int = Field(default=1, ge=1, le=4)
    auto_arrivals: bool = True
    low_seconds: int = Field(default=40, ge=1, le=300)
    burst_seconds: int = Field(default=12, ge=1, le=120)
    burst_count: int = Field(default=28, ge=1, le=30)
    aging_interval: int = Field(default=15, ge=1, le=3600)
    event: Literal["ambulance", "surge", "timeout", "beds", "routine", "critical",
                   "rescue_preempt", "mass", "operation", "scarce", "protected"] | None = None


class Presentation(BaseModel):
    action: Literal["prepare", "replay", "system_reset", "select", "initialize", "continue", "reset_scenario", "reset_all",
                    "run", "pause", "exit", "speed", "interval", "arrivals", "incident"]
    stage: int = Field(ge=0, le=9)
    scene: int = Field(ge=0, le=2147483647)
    instance: str = Field(pattern=r"^\d+-\d+$", max_length=64)
    value: int = Field(default=0, ge=0, le=2147483647)
    seed: int = Field(default=42, ge=1, le=2147483647)
    confirm: bool = False
    event: Literal["none", "bell", "timeout", "ambulance", "round", "review", "busy_consultation", "crisis", "batch", "burst"] = "none"


class ControllerKey(BaseModel):
    key: Literal["1", "2", "3", "A", "4", "5", "6", "B", "7", "8", "9", "C", "*", "0", "#", "D"]
    action: Literal["press", "release", "repeat"]
    source: Literal["pc", "virtual"]
    client: str = Field(pattern=r"^[0-9a-f]{32}$")
    scene: int = Field(ge=0, le=2147483647)
    instance: str = Field(pattern=r"^\d+-\d+$", max_length=64)


class Resources(BaseModel):
    nurses: int = Field(ge=3, le=9)
    doctors: int = Field(ge=1, le=3)
    er: int = Field(ge=1, le=2)
    triage: int = Field(ge=1, le=2)
    beds: int = Field(ge=1, le=10)
    trolleys: int = Field(ge=1, le=10)


def require_staff(session, role=None, allowed=ROLES):
    if not session.get("staff"):
        raise HTTPException(401, "請先登入院內帳號。")
    if role is not None and role not in allowed:
        raise HTTPException(403, "目前角色無法執行這項操作。")


def require_demo():
    if not DEMO:
        raise HTTPException(404, "展示模式未開啟。")


def public_patient(patient, include_symptoms=False):
    return {key: value for key, value in patient.items()
            if key != "owner" and (key not in {"symptoms", "care_history"} or include_symptoms)}


def active_tasks(state):
    return [task for task in state["tasks"] if task["status"] != "done"]


def owned_patient(state, session):
    claim = session.get("demo_case")
    owner = session.get("patient_owner")
    if claim and claim[0] == state["instance"]:
        for patient in state["patients"]:
            if patient["id"] == claim[1] and patient["owner"] in {"@p08", "@p07", "@waiting"}:
                return patient
    if owner:
        return next((p for p in state["patients"] if p["owner"] == owner), None)
    return None


def personal_map(state, patients, tasks, role=None):
    # Share the renderer, never another patient's record or unrelated tasks.
    staff = {role, *(t["nurse"] for t in tasks)}
    ids = {p["id"] for p in patients}
    return {"online": True, "scene": state["scene"], "clock_ms": state["clock_ms"],
            "walk_ms": state["walk_ms"], "corridor_bays": state["corridor_bays"],
            "simulation": {k: state["simulation"][k] for k in ("running", "speed", "clock_ms")},
            "patients": [public_patient(p) for p in patients],
            "staff": [{k: v for k, v in member.items() if k not in ("owner", "review", "control_owner")}
                      for member in state["staff"] if member["id"] in staff],
            "tasks": tasks,
            "trolleys": [c for c in state["trolleys"] if c["patient_id"] in ids or
                         any(c["task_id"] == t["id"] for t in tasks)]}


def project(state, view, session, role=None, developer=False):
    meta = {"online": state is not None, "demo": DEMO and not session.get("public"),
            "public": bool(session.get("public"))}
    if view in {"staff", "dashboard"}:
        meta["authenticated"] = bool(session.get("staff"))
    if view == "staff":
        meta["roles"] = sorted(ROLES) if meta["authenticated"] else []
    if state is None:
        return meta
    meta["instance"] = state["instance"]
    meta["revision"] = state["revision"]
    meta["scene"] = state["scene"]
    if view == "staff":
        guest = bool(DEMO and session.get("guest") and state["access"]["guests"] and not session.get("staff"))
        meta.update(guest=guest, guests_open=DEMO and state["access"]["guests"],
                    authenticated=meta["authenticated"] or guest)
    if view == "staff" and meta["authenticated"]:
        meta["roles"] = sorted(member["id"] for member in state["staff"] if member["status"] != "disabled")
        if guest:
            meta["roles"] = sorted(set(meta["roles"]) & NURSES)
    if view == "patient":
        meta["registration_open"] = state["access"]["registration"]
        patient = owned_patient(state, session)
        cases = [t for t in state["tasks"] if patient and t["patient_id"] == patient["id"]]
        task = max((t for t in cases if t["kind"] in {"aid", "site"}),
                   key=lambda t: (t["status"] != "done", t["id"]), default=None)
        nursing = next((t for t in cases if t["kind"] == "nursing_help" and t["status"] != "done"), None)
        transport = next((t for t in cases if t["kind"] == "transport" and t["status"] not in {"done", "returning"}), None)
        queues = state["clinic_schedule"]["queues"]
        position = next(({**entry, "kind": kind} for kind, entries in queues.items() for entry in entries
                         if patient and entry["patient_id"] == patient["id"]), None)
        return {**meta, "patient": public_patient(patient, True) if patient else None,
                "aging_interval": state["simulation"]["aging_interval"],
                "map": personal_map(state, [patient], [t for t in cases if t["status"] not in
                                      {"done", "returning"}]) if patient else None,
                "task": task, "nursing": nursing, "transport": transport, "queue": position}
    if view == "dashboard":
        fields = ("rooms", "beds", "trolleys", "resources", "staff", "events", "clock_ms", "walk_ms",
                  "simulation", "attendance", "statistics", "capacity", "emergencies", "event_queue", "ack_timeout", "nurse_metrics",
                  "triage_stations", "waiting_bays", "corridor_bays", "observation_queue", "performance", "care_settings", "care_statistics")
        tasks = active_tasks(state)
        finished = sorted((task for task in state["tasks"] if task["status"] == "done"),
                          key=lambda task: (task["finished_ms"], task["id"]), reverse=True)[:16]
        board = {**meta, **{key: state[key] for key in fields}, "history": finished,
                 "clinic_schedule": state.get("clinic_schedule"),
                 "controller": state.get("controller") if DEMO else None,
                 "congestion": state.get("congestion"), "resource_load": state.get("resource_load"),
                 "presentation": state.get("presentation") if DEMO else None,
                 "patients": [public_patient(p) for p in state["patients"]], "tasks": tasks}
        board["staff"] = [{k: v for k, v in m.items() if k != "control_owner"} for m in state["staff"]]
        board["access"] = state["access"]
        board["ambulance_arrivals"] = state.get("ambulance_arrivals", [])
        board["critical_cases"] = state.get("critical_cases", [])
        stage = (board["presentation"] or {}).get("stage", 0)
        presenting = bool(stage)
        revealed = DEMO and state.get("reaper_revealed", False) and stage in {0, 9}
        if presenting and revealed:
            board["reaper_revealed"] = True
            board["reaper_monitor"] = state.get("reaper_monitor")
        if presenting or not revealed:
            board["events"] = [event for event in board["events"] if event["kind"] != "reaper"]
        if not revealed and not (developer and meta["authenticated"] and not presenting):
            controller = board["controller"]
            if controller:
                key = controller.get("last_key")
                board["controller"] = {name: controller[name] for name in ("enabled", "gpio")}
                board["controller"]["last_key"] = key if key and key["key"] in "0*#BCD" else None
            for collection in ("tasks", "history", "emergencies"):
                board[collection] = [{**item, "source": "controller"} if item["source"] == "reaper" else item
                                     for item in board[collection]]
        return board
    if not meta["authenticated"] or role not in meta["roles"]:
        return meta
    tasks = [task for task in active_tasks(state) if task["nurse"] == role]
    room = next((r for r in [*state["rooms"], *state["resources"]] if r.get("doctor") == role), None)
    doctor = next((m for m in state["staff"] if m["id"] == role), None) if role in VISIT_ROLES else None
    cases = {task["patient_id"] for task in tasks}
    if room:
        cases.add(room["patient_id"])
    if doctor and doctor["review"]:
        cases.add(doctor["review"]["patient_id"])
    selected = next(m for m in state["staff"] if m["id"] == role)
    mine = bool(selected.get("control_owner") and selected["control_owner"] == session.get("player"))
    can_triage = role in NURSES and not tasks and not selected.get("controlled") and not guest
    site = next((task for task in tasks
                 if task["kind"] == "site" and task["status"] == "arrived" and not task["patient_id"]), None)
    return {
        "map": personal_map(state, [p for p in state["patients"] if p["id"] in cases], tasks, role),
        "simulation": state["simulation"], "presenting": state["presentation"].get("formal", False),
        "mine": mine, "ack_timeout": state["ack_timeout"],
        "member": {k: v for k, v in selected.items() if k != "control_owner"},
        "taken": [m["id"] for m in state["staff"] if m.get("controlled")],
        "offers": [{**offer, "patient": next((p["code"] for p in state["patients"]
                                             if p["id"] == offer["patient_id"]), "")}
                   for offer in state["offers"]] if mine and selected["mode"] == "Manual" and not tasks else [],
        "duty": [t for t in state["tasks"] if t["nurse"] == role and t["status"] == "done"][-20:],
        "alerts": [e for e in state["events"] if role in e["message"] and e["kind"] != "reaper"][:15],
        **meta, "role": role, "tasks": tasks, "room": room, "doctor": doctor, "can_triage": can_triage,
        "primary_cases": [public_patient(p, True) for p in [*state["patients"], *state["care_archive"]]
                          if doctor and p["primary_doctor_id"] == role],
        "cases": [public_patient(p, not guest) for p in state["patients"] if p["id"] in cases],
        "triage": [public_patient(p, True) for p in state["patients"]
                   if can_triage and p["status"] == "triage" and not p["ambulance"]],
        "nearby": [public_patient(p) for p in state["patients"]
                   if site and p["location"] == site["location"] and p["status"] not in {"discharged", "moving_bed", "moving_er", "moving_or", "moving_room"}],
        "suspended": [task for task in state["tasks"] if task["suspended_nurse"] and
                      f'N{task["suspended_nurse"]:02}' == role and
                      task["status"] in {"suspended", "parking_cart", "resuming"}],
    }


@app.get("/", include_in_schema=False)
async def index():
    return RedirectResponse("/dashboard")


@app.get("/api/floor-plan", include_in_schema=False)
def floor_plan():
    page = (WEB / "dashboard.html").read_text(encoding="utf-8")
    start = page.index('<div id="floor"')
    end = page.index("</div>", page.index("</div>", page.index('<div id="people"', start)) + 6)
    return Response(page[start:end+6], media_type="text/html")


@app.get("/patient", include_in_schema=False)
async def patient_page():
    return FileResponse(WEB / "patient.html")


@app.get("/staff", include_in_schema=False)
async def staff_page():
    return FileResponse(WEB / "staff.html")


@app.get("/dashboard", include_in_schema=False)
async def dashboard_page():
    return FileResponse(WEB / "dashboard.html")


def patient_url(request: Request):
    url = PATIENT_URL or str(request.url_for("patient_page"))
    parsed = urlsplit(url)
    if (len(url) > 512 or parsed.scheme not in {"http", "https"} or not parsed.hostname or
            parsed.username or parsed.password or parsed.path != "/patient" or parsed.query or parsed.fragment):
        raise HTTPException(503, "請將 ER_PATIENT_URL 設為可由手機開啟的完整 /patient 網址。")
    return url


@lru_cache(maxsize=16)
def patient_qr(url):
    image = qrcode.make(url, image_factory=SvgPathImage)
    output = BytesIO()
    image.save(output)
    return output.getvalue()


def public_url():
    try:
        url = TUNNEL_FILE.read_text(encoding="ascii")
        age = time.time() - TUNNEL_FILE.stat().st_mtime
    except (OSError, UnicodeError):
        return None
    if 0 <= age < 18 and re.fullmatch(r"https://[a-z0-9-]{1,63}\.trycloudflare\.com/patient", url):
        return url


@app.get("/api/demo/public-url")
async def public_status():
    require_demo()
    return JSONResponse({"url": public_url()}, headers={"Cache-Control": "no-store"})


@app.get("/api/demo/public-qr.svg")
async def public_code(url: str):
    require_demo()
    if not url or url != public_url():
        raise HTTPException(404, "公開入口未連線。")
    return Response(patient_qr(url), media_type="image/svg+xml", headers={"Cache-Control": "no-store"})


@app.get("/api/demo/patient-url")
async def demo_patient_url(request: Request):
    require_demo()
    return {"url": patient_url(request)}


@app.get("/api/demo/patient-qr.svg")
async def demo_patient_qr(request: Request):
    require_demo()
    return Response(patient_qr(patient_url(request)), media_type="image/svg+xml")


@app.get("/api/state/{view}")
async def get_state(view: Literal["patient", "staff", "dashboard"], request: Request, role: str = "", developer: bool = False):
    if view == "patient" and not request.session.get("patient_owner"):
        request.session["patient_owner"] = secrets.token_hex(32)
    try:
        state = await core("STATE")
    except HTTPException as error:
        if error.status_code != 503:
            raise
        state = None
    return project(state, view, request.session, role, developer)


@app.post("/api/patient/register")
async def register(body: Registration, request: Request):
    owner = request.session.get("patient_owner")
    if not owner:
        raise HTTPException(409, "請先載入病患頁面。")
    symptoms = " ".join(body.symptoms.split())
    if not symptoms or any(ord(char) < 32 or 0xD800 <= ord(char) <= 0xDFFF for char in symptoms):
        raise HTTPException(422, "請輸入有效的症狀描述。")
    state = await core("STATE")
    if owned_patient(state, request.session):
        raise HTTPException(409, "目前已有掛號案件。")
    return public_patient(await core("REGISTER", owner, body.location, symptoms, display_name(body.display_id)), True)


@app.post("/api/patient/help")
async def help_patient(request: Request):
    patient = owned_patient(await core("STATE"), request.session)
    if not patient:
        raise HTTPException(404, "找不到目前案件。")
    return await core("HELP", patient["id"], patient["owner"])


@app.post("/api/patient/nursing-help")
async def nursing_help(request: Request):
    patient = owned_patient(await core("STATE"), request.session)
    if not patient:
        raise HTTPException(404, "找不到目前案件。")
    return await core("HELP", patient["id"], patient["owner"], "nursing")


@app.post("/api/patient/new")
async def new_case(request: Request):
    patient = owned_patient(await core("STATE"), request.session)
    if patient and patient["status"] != "discharged":
        raise HTTPException(409, "目前案件尚未結束。")
    request.session.pop("demo_case", None)
    request.session["patient_owner"] = secrets.token_hex(32)
    return {"ok": True}


@app.post("/api/demo/claim/{code}")
async def claim_demo(code: Literal["P08", "P07", "P06"], request: Request):
    require_demo()
    state = await core("STATE")
    owners = {"P08": "@p08", "P07": "@p07", "P06": "@waiting"}
    patient = next((p for p in state["patients"] if p["owner"] == owners[code]), None)
    if not patient:
        raise HTTPException(404, "請先由醫護端載入對應的展示場景。")
    current = owned_patient(state, request.session)
    if current and current["id"] != patient["id"] and current["status"] != "discharged":
        raise HTTPException(409, "這個瀏覽器已有案件，請使用另一個瀏覽器或無痕視窗。")
    request.session["demo_case"] = [state["instance"], patient["id"]]
    return public_patient(patient, True)


@app.post("/api/staff/login")
async def login(body: Login, request: Request):
    if not STAFF_PASSWORD:
        raise HTTPException(503, "請先設定院內帳密。")
    user_ok = secrets.compare_digest(body.username.encode(), STAFF_USER.encode())
    password_ok = secrets.compare_digest(body.password.encode(), STAFF_PASSWORD.encode())
    if not (user_ok and password_ok):
        raise HTTPException(401, "院內帳號或密碼錯誤。")
    request.session["staff"] = True
    request.session.setdefault("player", secrets.token_hex(32))
    return {"ok": True}


@app.post("/api/staff/logout")
async def logout(request: Request):
    request.session.pop("staff", None)
    request.session.pop("guest", None)
    request.session.pop("player", None)
    return {"ok": True}


@app.post("/api/demo/access")
async def access(body: Access, request: Request):
    require_demo()
    require_staff(request.session)
    return await core("ACCESS", int(body.registration), int(body.guests), body.instance)


@app.post("/api/staff/join")
async def join(request: Request):
    require_demo()
    if not (await core("STATE"))["access"]["guests"]:
        raise HTTPException(403, "本場未開放訪客接管。")
    request.session["guest"] = True
    request.session.setdefault("player", secrets.token_hex(32))
    return {"ok": True}


@app.post("/api/staff/control")
async def control(body: Player, request: Request):
    staff = request.session.get("staff")
    if not staff and not (DEMO and request.session.get("guest")):
        raise HTTPException(401, "請先加入。")
    if body.role not in NURSES:
        raise HTTPException(403, "醫師為自動模式。")
    owner = request.session.setdefault("player", secrets.token_hex(32))
    return await core("PLAYER", body.role, owner, body.instance, body.action, body.version,
                      display_name(body.display_id), "staff" if staff else "guest",
                      body.target, body.lease, body.phase, body.destination)


@app.post("/api/staff/task/{task_id}")
async def task_action(task_id: int, body: TaskAction, request: Request):
    require_staff(request.session, body.role, NURSES)
    value = body.patient if body.action == "link" else body.level
    return await core("TASK", body.role, task_id, body.lease,
                      body.action, value, int(body.needs_bed), body.instance, int(body.needs_er), body.assessment, int(body.needs_stretcher))


@app.post("/api/staff/triage/{patient_id}/start")
async def triage_start(patient_id: int, body: TriageStart, request: Request):
    require_staff(request.session, body.role, NURSES)
    return await core("TRIAGE_START", body.role, patient_id, body.instance)


@app.post("/api/staff/visit/{patient_id}")
async def visit(patient_id: int, body: Visit, request: Request):
    require_staff(request.session, body.role, VISIT_ROLES)
    return public_patient(await core("VISIT", body.role, patient_id, body.action, body.outcome, body.surgery_urgency), True)


@app.post("/api/staff/bed/{patient_id}/release")
async def release(patient_id: int, body: RoleAction, request: Request):
    require_staff(request.session, body.role, VISIT_ROLES)
    return public_patient(await core("RELEASE", body.role, patient_id))


@app.post("/api/staff/review/{patient_id}")
async def review(patient_id: int, body: Review, request: Request):
    require_staff(request.session, body.role, VISIT_ROLES)
    return public_patient(await core("REVIEW", body.role, patient_id, body.lease, body.review_id,
                                     body.action, body.outcome, body.instance), True)


@app.post("/api/demo/care/settings")
async def set_care(body: CareSettings, request: Request):
    require_demo()
    require_staff(request.session)
    return await core("CARE_CONFIG", body.round_interval, body.round_min, body.round_max, body.observation_min,
                      body.observation_max, body.postoperative_min, body.postoperative_max,
                      body.abnormal_rate, body.surgery_rate)


@app.post("/api/demo/care/scenario")
async def load_care_demo(body: CareDemo, request: Request):
    require_demo()
    require_staff(request.session)
    return await core("CARE_DEMO", body.event, body.patient)


@app.post("/api/demo/load")
async def load_demo(body: Demo, request: Request):
    require_demo()
    require_staff(request.session)
    return await core("DEMO", body.scenario)


@app.post("/api/demo/simulation")
async def control_simulation(body: Simulation, request: Request):
    require_demo()
    require_staff(request.session)
    if body.action in {"reset", "start"}:
        return await core("SIM", body.action, body.seed, body.initial, body.interval, body.speed)
    if body.action == "arrivals":
        return await core("SIM", "arrivals", int(body.auto_arrivals))
    if body.action == "congestion":
        return await core("SIM", "congestion", body.seed, body.initial, body.interval,
                          body.low_seconds, body.burst_seconds, body.burst_count)
    if body.action == "configure":
        return await core("SIM", "configure", body.interval, body.speed)
    if body.action == "aging":
        return await core("SIM", "aging", body.aging_interval)
    if body.action == "event":
        if body.event is None:
            raise HTTPException(422, "請選擇要觸發的事件。")
        return await core("SIM", "event", body.event)
    return await core("SIM", body.action)


@app.post("/api/demo/presentation")
async def control_presentation(body: Presentation, request: Request):
    require_demo()
    require_staff(request.session)
    event = "confirm" if body.confirm and body.action in {"prepare", "replay", "system_reset"} else body.event
    return await core("PRESENTATION", body.action, body.stage, body.scene, body.value, body.seed, event, body.instance)


@app.post("/api/demo/controller")
async def controller_key(body: ControllerKey, request: Request):
    require_demo()
    require_staff(request.session)
    return await core("KEY", body.key, body.action, body.source, body.client, body.scene, body.instance)


@app.post("/api/demo/resources")
async def set_resources(body: Resources, request: Request):
    require_demo()
    require_staff(request.session)
    return await core("RESOURCES", body.nurses, body.doctors, body.er, body.triage, body.beds, body.trolleys)


@app.post("/api/demo/emergency/{patient_id}")
async def dashboard_emergency(patient_id: int, request: Request):
    require_demo()
    require_staff(request.session)
    return await core("EMERGENCY", patient_id)


@app.post("/api/demo/bell")
async def simulate_bell(request: Request):
    require_demo()
    require_staff(request.session)
    return await core("BELL")


@app.websocket("/ws/{view}")
async def websocket_feed(websocket: WebSocket, view: Literal["patient", "staff", "dashboard"]):
    origin = websocket.headers.get("origin")
    if origin and urlsplit(origin).netloc != websocket.headers.get("host"):
        await websocket.close(code=1008)
        return
    await websocket.accept()
    feed = websocket.app.state.feed
    role = websocket.query_params.get("role")
    developer = websocket.query_params.get("developer") == "1"
    last_version = object()
    elapsed = 0
    sequence = -1
    heartbeat = 4 if view == "dashboard" else 8
    try:
        while True:
            async with feed.changed:
                await feed.changed.wait_for(lambda: sequence != feed.sequence)
                sequence, state = feed.sequence, feed.state
            version = (state["instance"], state["revision"]) if state else None
            if version != last_version or elapsed >= heartbeat:
                await websocket.send_json(project(state, view, websocket.session, role, developer))
                last_version, elapsed = version, 0
            elapsed += 1
    except (WebSocketDisconnect, OSError):
        return
