"""Patient-only ASGI service. No router or static mount from the LAN application."""
import re
import secrets
import time
from collections import Counter

from fastapi import FastAPI, HTTPException, Request, WebSocket
from fastapi.responses import FileResponse, JSONResponse
from starlette.middleware.sessions import SessionMiddleware

from . import app as lan

ASSETS = {"patient.js", "shared.js", "floor.js", "mobile.js", "style.css", "dashboard.css"}
HOST = re.compile(r"[a-z0-9-]{1,63}\.trycloudflare\.com")
gateway_id = secrets.token_hex(16)
limits = {}
sockets = Counter()


def limited(bucket, limit, seconds=60):
    now = time.monotonic()
    if len(limits) >= 4096:
        for key, (_, end) in list(limits.items()):
            if now >= end:
                del limits[key]
        if bucket not in limits and len(limits) >= 4096:
            return True
    count, end = limits.get(bucket, (0, 0))
    if now >= end:
        count, end = 0, now + seconds
    limits[bucket] = (count + 1, end)
    return count >= limit


def address(request):
    # Only the loopback tunnel process reaches this server.
    return request.headers.get("cf-connecting-ip", request.client.host)


def same_origin(request):
    host = request.headers.get("host", "")
    return HOST.fullmatch(host) and request.headers.get("origin") == "https://" + host


app = FastAPI(docs_url=None, redoc_url=None, openapi_url=None, lifespan=lan.lifespan, redirect_slashes=False)
app.add_middleware(SessionMiddleware, secret_key=secrets.token_hex(32), session_cookie="__Host-er-patient",
                   same_site="strict", https_only=True, max_age=8 * 3600)
app.middleware("http")(lan.fence_demo_requests)


@app.middleware("http")
async def boundary(request: Request, call_next):
    if not HOST.fullmatch(request.headers.get("host", "")):
        return JSONResponse({}, 403)
    if request.method == "POST":
        if not same_origin(request) or not request.headers.get("x-er-instance"):
            return JSONResponse({"detail": "請從本場掛號頁操作。"}, 403)
        length = request.headers.get("content-length", "")
        if not length.isascii() or not length.isdigit() or len(length) > 4 or int(length) > 2048 or "transfer-encoding" in request.headers:
            return JSONResponse({}, 413)
        if request.headers.get("content-type", "").split(";")[0] != "application/json":
            return JSONResponse({}, 415)
    if limited(("requests", address(request)), 600):
        return JSONResponse({"detail": "連線頻繁，請稍後再試。"}, 429)
    response = await call_next(request)
    response.headers.update({"Cache-Control": "private, no-store", "X-Content-Type-Options": "nosniff",
                             "Referrer-Policy": "no-referrer",
                             "Content-Security-Policy": "default-src 'self'; style-src 'self' 'unsafe-inline'; "
                             "connect-src 'self' wss://" + request.headers["host"] +
                             "; frame-ancestors 'none'; base-uri 'none'; form-action 'self'"})
    return response


@app.get("/patient")
async def page():
    return FileResponse(lan.WEB / "patient.html", headers={"X-ER-Gateway": gateway_id})


@app.get("/assets/{name}")
async def asset(name: str):
    if name not in ASSETS:
        raise HTTPException(404)
    return FileResponse(lan.WEB / name)


app.get("/api/floor-plan")(lan.floor_plan)


@app.get("/api/state/patient")
async def state(request: Request):
    request.session["public"] = True
    request.session.setdefault("patient_owner", secrets.token_hex(32))
    return lan.project(request.app.state.feed.state, "patient", request.session)


def check(request, kind):
    owner = request.session.get("patient_owner")
    if not owner:
        raise HTTPException(403, "請先載入病患頁。")
    if (limited((kind, owner), 4 if kind == "register" else 8) or
            limited((kind, address(request)), 80 if kind == "register" else 160) or
            limited(("total", kind), 120 if kind == "register" else 240)):
        raise HTTPException(429, "操作頻繁，請稍後再試。")


@app.post("/api/patient/register")
async def register(body: lan.Registration, request: Request):
    check(request, "register")
    body.symptoms = secrets.choice(("模擬頭暈", "模擬腹部不適", "模擬扭傷"))
    return await lan.register(body, request)


@app.post("/api/patient/help")
async def help_patient(request: Request):
    check(request, "help")
    return await lan.help_patient(request)


@app.websocket("/ws/patient")
async def patient_socket(websocket: WebSocket):
    owner = websocket.session.get("patient_owner")
    if not owner or not same_origin(websocket) or sockets[owner] >= 3 or sum(sockets.values()) >= 150:
        await websocket.close(code=1008)
        return
    sockets[owner] += 1
    try:
        await lan.websocket_feed(websocket, "patient")
    finally:
        sockets[owner] -= 1
        if not sockets[owner]:
            del sockets[owner]
