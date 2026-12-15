#!/usr/bin/env python3
"""A cogent workspace of its own on this machine, for as long as this runs: a real cogent that belongs to no
Softmax account, for a copy of LMMS (or any AIDE 2 app) to connect to.

    cd METTA && python scripts/token_broker_client.py exec --scope user/ide-testing --reason 'Try LMMS with a test cogent' -- \\
        .venv/bin/python /path/to/tests/aide/test-workspace.py [IMAGE]
    python3 tests/aide/test-workspace.py --sweep

It is Softmax's own workspace-image test (metta, packages/softmax-ide/tests/system/workspace-image.py) made to
stay: the workspace image in a Docker container with a volume of its own, and Softmax's relay code in this
process, on a loopback port, with a cache container of its own. So it runs under the Python of a metta checkout
(for `observatory_api`), and needs OPENROUTER_API_KEY, the dedicated test key of `user/ide-testing`, which the
cogent's model is paid from. IMAGE is `aide-harness:main-local` unless named: the harness every workspace
follows (build it from aide-harness: `docker build -f image/Dockerfile -t aide-harness:main-local .`). Build it for
this machine's own processor: the image's sandbox does not start under emulation. aide-harness-v4 works too.

When the cogent is there it prints one line,

    {"workspace": {"relay": "http://127.0.0.1:PORT", "id": "...", "token": "..."}}

and an app connects with AIDE_RELAY_URL, AIDE_WORKSPACE_ID and SOFTMAX_TOKEN set to those. Nothing of
softmax.com is asked and no account is used. The token is made up for this run and is worth nothing after it.

It ends at Ctrl-C or a kill, and then removes all it made: the workspace's container and its volume (and with
the volume everything the cogent wrote), the cache's container and the bootstrap file. Every container and
volume it makes is labelled `softmax.lmms-test-workspace`, and `--sweep` removes whatever carries that label:
what a run that was killed outright left behind. `--sweep` needs only Docker.
"""
import asyncio
import json
import os
import secrets
import signal
import socket
import subprocess
import sys
import tempfile
from contextlib import AsyncExitStack
from datetime import UTC, datetime, timedelta
from pathlib import Path
from uuid import UUID, uuid4

LABEL = "softmax.lmms-test-workspace"


def docker_now(*args: str, timeout: int = 60) -> str:
    result = subprocess.run(["docker", *args], check=True, capture_output=True, text=True, timeout=timeout)
    return (result.stdout + result.stderr if args[0] == "logs" else result.stdout).strip()


def sweep() -> int:
    """Removes every container and volume a run of this made and did not remove."""
    containers = docker_now("ps", "-aq", "--filter", f"label={LABEL}").split()
    if containers:
        docker_now("rm", "-f", *containers)
    volumes = docker_now("volume", "ls", "-q", "--filter", f"label={LABEL}").split()
    if volumes:
        docker_now("volume", "rm", "-f", *volumes)
    print(f"removed {len(containers)} containers and {len(volumes)} volumes")
    return 0


if "--sweep" in sys.argv[1:]:
    sys.exit(sweep())

import uvicorn  # noqa: E402
from fastapi import FastAPI, HTTPException, Request, WebSocket  # noqa: E402
from redis.asyncio import Redis  # noqa: E402

from observatory_api.clients import aide_pipe, workspace_control  # noqa: E402
from observatory_api.clients import workspace_transport as relay  # noqa: E402
from observatory_api.clients.relay_cache.client import RelayCache  # noqa: E402


async def docker(*args: str, timeout: int = 60) -> str:
    return await asyncio.to_thread(docker_now, *args, timeout=timeout)


def note(text: str) -> None:
    print(text, file=sys.stderr, flush=True)


async def main() -> None:
    named = [arg for arg in sys.argv[1:] if not arg.startswith("-")]
    image = named[0] if named else "aide-harness:main-local"
    key = os.environ.get("OPENROUTER_API_KEY")
    assert key, "OPENROUTER_API_KEY, the test key of user/ide-testing, is required: see this file's first lines"
    workspace_id = uuid4()
    name = f"lmms-test-workspace-{workspace_id.hex[:12]}"
    # The workspace's own credential, and the one the app shows. Both are made up here.
    credential = secrets.token_urlsafe(32)
    token = secrets.token_urlsafe(32)
    folder = Path(tempfile.mkdtemp(prefix="lmms-test-workspace-"))
    folder.chmod(0o755)
    bootstrap = folder / "bootstrap.json"
    listener = socket.socket()
    listener.bind(("0.0.0.0", 0))
    port = listener.getsockname()[1]
    bootstrap.write_text(json.dumps({"workspace_id": str(workspace_id),
                                     "platform_url": f"http://host.docker.internal:{port}", "credential": credential}))
    bootstrap.chmod(0o644)  # The image's user must read the mount.

    stop = asyncio.Event()
    for each in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        asyncio.get_running_loop().add_signal_handler(each, stop.set)

    async with AsyncExitStack() as cleanup:
        cleanup.callback(folder.rmdir)
        cleanup.callback(bootstrap.unlink)
        cleanup.callback(listener.close)
        assert json.loads(await docker("image", "inspect", image))[0]["Config"]["User"] == "10000:10000", "Not a workspace image"
        await docker("volume", "create", "--label", LABEL, name)
        cleanup.push_async_callback(docker, "volume", "rm", "-f", name)
        await docker("run", "--rm", "--label", LABEL, "--user", "0", "--entrypoint", "/bin/sh", "-v", f"{name}:/workspace",
                     image, "-c", "chown 10000:10000 /workspace")
        await docker("create", "--label", LABEL, "--name", f"{name}-cache", "-p", "127.0.0.1::6379", "valkey/valkey:9.1.2-alpine",
                     timeout=300)
        cleanup.push_async_callback(docker, "rm", "-f", f"{name}-cache")
        await docker("start", f"{name}-cache")
        cache_port = (await docker("port", f"{name}-cache", "6379/tcp")).rsplit(":", 1)[1]
        cache = Redis(host="127.0.0.1", port=int(cache_port))
        cleanup.push_async_callback(cache.aclose)
        client = RelayCache(cache)
        app = FastAPI()

        @app.websocket("/v2/workspaces/{identity}/connection")
        async def connection(identity: UUID, websocket: WebSocket):
            if identity != workspace_id or websocket.headers.get("authorization") != f"Bearer {credential}":
                await websocket.close(code=1008)
                return
            await relay.connection(websocket, client, workspace_id=workspace_id)

        @app.websocket("/v2/workspaces/{identity}/aide/2/backend")
        async def backend(identity: UUID, websocket: WebSocket):
            if await aide_pipe.first_frame_token(websocket) != credential or identity != workspace_id:
                await websocket.close(code=1008)
                return
            await aide_pipe.backend(websocket, client, workspace_id=workspace_id)

        async def admitted(_: bool) -> aide_pipe.ProtocolError | None:
            # Nothing here stops or pauses the workspace, so there is nothing to refuse an app for.
            return None

        # The app's side, which Softmax serves to the workspace's owner. Here whoever shows the token is the owner.
        @app.websocket("/v2/workspaces/{identity}/aide/2/frontend")
        async def frontend(identity: UUID, websocket: WebSocket):
            if await aide_pipe.first_frame_token(websocket) != token or identity != workspace_id:
                await websocket.close(code=1008)
                return
            await aide_pipe.frontend(websocket, client, workspace_id=workspace_id, admit=admitted)

        @app.put("/v2/workspaces/{identity}/inference")
        async def inference(identity: UUID, request: Request):
            if identity != workspace_id or request.headers.get("authorization") != f"Bearer {credential}":
                raise HTTPException(403)
            now = datetime.now(UTC)
            return {"lease_id": uuid4(), "key": key, "expires_at": now + timedelta(hours=1),
                    "renew_at": now + timedelta(minutes=30), "allowance_usd": 1}

        server = uvicorn.Server(uvicorn.Config(app, log_level="warning", access_log=False))
        # The signals are this program's: uvicorn would take them for itself.
        server.install_signal_handlers = lambda: None
        serving = asyncio.create_task(server.serve(sockets=[listener]))
        try:
            await docker(
                "run", "-d", "--label", LABEL, "--name", name, "--read-only", "--cap-drop", "ALL",
                "--security-opt", "no-new-privileges",
                # As Softmax's own test runs it: the image's sandbox makes namespaces, which Docker's defaults refuse.
                "--security-opt", "seccomp=unconfined", "--security-opt", "systempaths=unconfined",
                "--tmpfs", "/tmp:rw,size=1g", "--add-host", "host.docker.internal:host-gateway",
                "--mount", f"type=volume,src={name},dst=/workspace",
                "--mount", f"type=bind,src={bootstrap},dst=/run/workspace/bootstrap.json,readonly", image)
            note(f"started {name}; waiting for the cogent")
            async with asyncio.timeout(300):
                while not stop.is_set():
                    status = await workspace_control.control(client, workspace_id=workspace_id, request_sleep=False)
                    if status != "unavailable" and status.ready:
                        break
                    assert await docker("inspect", "--format", "{{.State.Running}}", name) == "true", "The workspace stopped"
                    await asyncio.sleep(2)
            if not stop.is_set():
                print(json.dumps({"workspace": {"relay": f"http://127.0.0.1:{port}", "id": str(workspace_id), "token": token}}),
                      flush=True)
            await stop.wait()
        finally:
            note(f"removing {name}, its cache and its volume")
            if await docker("ps", "-a", "--filter", f"name=^{name}$", "--format", "{{.Names}}"):
                if os.environ.get("TEST_WORKSPACE_LOG"):
                    Path(os.environ["TEST_WORKSPACE_LOG"]).write_text(await docker("logs", name))
                await docker("rm", "-f", name)
            server.should_exit = True
            await serving
    note("removed")


if __name__ == "__main__":
    asyncio.run(main())
