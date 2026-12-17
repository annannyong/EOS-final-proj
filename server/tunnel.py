"""Explicitly serve only the loopback patient app through a Quick Tunnel."""
import asyncio
import os
from pathlib import Path
import re
import shutil
import socket
import sys
import time
from urllib.request import urlopen

import uvicorn

from .app import TUNNEL_FILE
from .public import app, gateway_id


def healthy(url):
    try:
        with urlopen(url, timeout=5) as response:
            return response.status == 200 and response.headers.get("X-ER-Gateway") == gateway_id
    except OSError:
        return False


async def run():
    binary = shutil.which("cloudflared") or str(Path.home() / ".local/bin/cloudflared")
    # Bind first: never publish an unrelated service if the port was already occupied.
    with socket.socket() as sock:
        # An immediate restart can leave accepted connections in TIME_WAIT.
        # SO_REUSEADDR still excludes an existing listener on this address.
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.bind(("127.0.0.1", 3001))
        sock.listen()
        server = uvicorn.Server(uvicorn.Config(app, proxy_headers=False, access_log=False, ws_max_size=4096))
        gateway = asyncio.create_task(server.serve(sockets=[sock]))
        while not server.started:
            if gateway.done():
                return await gateway
            await asyncio.sleep(.1)
        TUNNEL_FILE.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        TUNNEL_FILE.unlink(missing_ok=True)
        child = None
        try:
            child = await asyncio.create_subprocess_exec(
                binary, "tunnel", "--no-autoupdate", "--url", "http://127.0.0.1:3001",
                env={k: v for k, v in os.environ.items() if not k.startswith("ER_")},
                stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.STDOUT)
            url = None
            probe = None
            last = attempted = 0
            while not gateway.done() and child.returncode is None:
                try:
                    line = await asyncio.wait_for(child.stdout.readline(), .5)
                except asyncio.TimeoutError:
                    line = b""
                if line:
                    message = line.decode(errors="replace")
                    match = re.search(r"https://[a-z0-9-]+\.trycloudflare\.com\b", message)
                    if match:
                        url = match.group() + "/patient"
                    if "ERR" in message or "WRN" in message or "Registered tunnel" in message:
                        print(message.strip(), file=sys.stderr)
                if probe and probe.done():
                    if probe.result() and app.state.feed.state:
                        temporary = TUNNEL_FILE.with_suffix(".tmp")
                        temporary.write_text(url, encoding="ascii")
                        temporary.replace(TUNNEL_FILE)
                        if not last:
                            print("Public", url, flush=True)
                        last = time.monotonic()
                    else:
                        TUNNEL_FILE.unlink(missing_ok=True)
                        if last is not None:
                            print("Public gateway unavailable. Retrying HTTPS.", file=sys.stderr)
                        last = None
                    probe = None
                if url and not probe and time.monotonic() - attempted > 6:
                    attempted = time.monotonic()
                    probe = asyncio.create_task(asyncio.to_thread(healthy, url))
            if child.returncode:
                raise SystemExit(child.returncode)
        finally:
            TUNNEL_FILE.unlink(missing_ok=True)
            if child and child.returncode is None:
                child.terminate()
                try:
                    await asyncio.wait_for(child.wait(), 6)
                except asyncio.TimeoutError:
                    child.kill()
                    await child.wait()
            server.should_exit = True
            await gateway


if __name__ == "__main__":
    try:
        asyncio.run(run())
    except KeyboardInterrupt:
        pass
