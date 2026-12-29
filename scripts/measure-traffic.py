"""Measure server traffic for one fixed two-player game.

Starts throwaway Redis and PostgreSQL containers, runs the already built
server, plays the same moves every time and prints the last traffic totals.

Build first:  .\\build.bat server
Run:          python scripts\\measure-traffic.py monolith
              python scripts\\measure-traffic.py split
Requires Docker and the Python package "websockets".
"""

import asyncio
import json
import os
import subprocess
import sys
import tempfile
import time
import uuid
from pathlib import Path

import websockets

ROOT = Path(__file__).resolve().parent.parent
SERVER = ROOT / "build" / "KungFuChessServer.exe"
CLIENT_PORT = 9011
AUTH_PORT = 9012
REDIS_PORT = 6390
PG_PORT = 5439
QUIET_S = 3.0
REPORT_MS = 1000

# (seconds to wait first, player index, wire command)
SCENARIO = [
    (0.0, 0, "WMe2e4"),
    (2.5, 1, "BMe7e5"),
    (2.5, 0, "WMg1f3"),
    (2.5, 1, "BMb8c6"),
    (2.5, 0, "WJa2"),
]


def docker(*args, check=True):
    return subprocess.run(["docker", *args], check=check, capture_output=True,
                          text=True)


def wait_for_postgres(name):
    for _ in range(60):
        ready = docker("exec", name, "pg_isready", "-h", "127.0.0.1",
                       check=False)
        if ready.returncode == 0:
            return
        time.sleep(0.5)
    raise RuntimeError("PostgreSQL did not become ready")


def server_env(logs):
    env = dict(os.environ)
    # The server does not override variables that are already set, so these
    # win over the values in .env.
    env.update({
        "REDIS_URL": f"redis://127.0.0.1:{REDIS_PORT}",
        "USERS_DATABASE_URL":
            f"postgresql://postgres:measure@127.0.0.1:{PG_PORT}/kfc",
        "TRAFFIC_LOG_INTERVAL_MS": str(REPORT_MS),
        "SERVER_TICK_MS": "50",
    })
    env.setdefault("SESSION_TICKET_SECRET", "measure-only-secret")
    dotenv = ROOT / ".env"
    if dotenv.exists():
        for line in dotenv.read_text(encoding="utf-8").splitlines():
            if line.startswith("LIBPQ_HOME="):
                libpq = line.split("=", 1)[1].strip()
                env["PATH"] = os.path.join(libpq, "bin") + os.pathsep + env["PATH"]
    return env


def start_server(role, port, logs, extra):
    env = server_env(logs)
    env.update({"SERVER_ROLE": role, "WS_PORT": str(port),
                "CONTAINER_ID": f"measure-{role}",
                "SERVER_LOG_PATH": str(logs / f"{role}.log")})
    env.update(extra)
    out = open(logs / f"{role}.out", "w", encoding="utf-8")
    return subprocess.Popen([str(SERVER)], cwd=ROOT, env=env, stdout=out,
                            stderr=subprocess.STDOUT)


async def connect(name):
    ws = await websockets.connect(f"ws://127.0.0.1:{CLIENT_PORT}")
    await ws.recv()
    await ws.send(f"AUTH {name} measurepass1")
    reply = json.loads(await ws.recv())
    if reply.get("type") != "auth_ok":
        raise RuntimeError(f"auth failed: {reply}")
    return ws


async def collect(ws, state):
    async for raw in ws:
        message = json.loads(raw)
        state["last"] = time.monotonic()
        if message.get("type") == "error" or message.get("status") == "rejected":
            state["errors"].append(message.get("reason"))


async def play():
    players = [await connect("measure_a"), await connect("measure_b")]
    state = {"last": time.monotonic(), "errors": []}
    readers = [asyncio.create_task(collect(ws, state)) for ws in players]

    await players[0].send("CREATE_ROOM meas1")
    await asyncio.sleep(1.0)
    await players[1].send("JOIN_ROOM meas1")
    await asyncio.sleep(1.0)
    for delay, player, command in SCENARIO:
        await asyncio.sleep(delay)
        await players[player].send(command)

    # Wait until every motion and rest ended, then for one more report.
    state["last"] = time.monotonic()
    while time.monotonic() - state["last"] < QUIET_S:
        await asyncio.sleep(0.1)

    for reader in readers:
        reader.cancel()
    return players, state["errors"]


async def run_scenario(logs, roles):
    players, errors = await play()
    # Read the totals before closing: disconnecting produces extra traffic.
    totals = {}
    for role in roles:
        lines = (logs / f"{role}.out").read_text(encoding="utf-8",
                                                 errors="replace")
        reports = [l for l in lines.splitlines() if "[Traffic] totals:" in l]
        totals[role] = reports[-1].split("totals: ")[1] if reports else "none"
    for ws in players:
        await ws.close()
    return totals, errors


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "monolith"
    if mode not in ("monolith", "split"):
        sys.exit("usage: measure-traffic.py [monolith|split]")
    if not SERVER.exists():
        sys.exit("build the server first: .\\build.bat server")

    suffix = uuid.uuid4().hex[:8]
    redis = f"kfc-measure-redis-{suffix}"
    postgres = f"kfc-measure-pg-{suffix}"
    logs = Path(tempfile.mkdtemp(prefix="kfc-measure-"))
    containers, servers = [], []
    try:
        docker("run", "--rm", "-d", "--name", redis, "-p",
               f"127.0.0.1:{REDIS_PORT}:6379", "redis:7")
        containers.append(redis)
        docker("run", "--rm", "-d", "--name", postgres, "-p",
               f"127.0.0.1:{PG_PORT}:5432", "-e",
               "POSTGRES_PASSWORD=measure", "-e", "POSTGRES_DB=kfc",
               "postgres:16")
        containers.append(postgres)
        wait_for_postgres(postgres)

        if mode == "split":
            roles = ["auth", "edge"]
            servers.append(start_server("auth", AUTH_PORT, logs, {}))
            time.sleep(2)
            servers.append(start_server(
                "edge", CLIENT_PORT, logs,
                {"AUTH_CONTAINER_ID": "measure-auth"}))
        else:
            roles = ["monolith"]
            servers.append(start_server("monolith", CLIENT_PORT, logs, {}))
        time.sleep(2)

        totals, errors = asyncio.run(run_scenario(logs, roles))
        for role, line in totals.items():
            print(f"[{role}] {line}")
        if errors:
            sys.exit(f"scenario had rejected commands: {errors}")
    finally:
        for server in servers:
            server.kill()
        for name in containers:
            docker("stop", name, check=False)
        print(f"server logs: {logs}")


if __name__ == "__main__":
    main()
