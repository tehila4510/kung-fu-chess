---
name: Step 4 Docker Compose
overview: Enable a Linux multi-stage Docker image for KungFuChessServer (CMake fixes + glibc base), then a four-service Compose stack (postgres, redis, auth, edge) wired from repo-root `.env`, leaving native `server-test` / CI unchanged.
todos:
  - id: cmake-linux
    content: Gate _WIN32_WINNT behind WIN32; add Threads::Threads for non-Windows server targets in CMakeLists.txt
    status: completed
  - id: dockerfile
    content: "Add .dockerignore + multi-stage Dockerfile (debian bookworm: apt header-only deps + git clone asio/hiredis/bcrypt; CMake build KungFuChessServer; slim runtime + libpq5 + non-root)"
    status: completed
  - id: compose
    content: "Add docker-compose.yml: postgres, redis, auth, edge with healthchecks and depends_on"
    status: completed
  - id: env-docs
    content: Extend .env.example for Compose URLs/secrets; README + agents/architecture sync; confirm .env stays gitignored
    status: completed
isProject: false
---

# Step 4: Docker Compose (auth + edge)

## Decisions locked in

- Compose services: **`postgres`**, **`redis`**, **`auth`**, **`edge`** only (no monolith, no graphics).
- Image build deps: **apt for header-only** libs where Debian bookworm packages exist; **git clone inside the build stage** only for libs that need compilation or a pinned version. Never copy a Windows host `third_party/` tree.
- Base image: **`debian:bookworm-slim` (glibc)** — safer default than Alpine/musl for hiredis, vendored bcrypt C, and libpq.
- Graphics client: **out of scope** (no image, no service, no compose mention).

## Findings that drive the plan

### CMake Linux blockers (must fix before Dockerfile builds)

In [`CMakeLists.txt`](CMakeLists.txt):

- `_WIN32_WINNT=0x0601` is applied **unconditionally** to `hiredis_vendored` (L180) and `KungFuChessServer` / `KungFuChessServerTests` compile defs (L240–245, ~L327–331). Socket **link** libs are correctly behind `if(WIN32)` (L246–248); the **define is not**.
- No `find_package(Threads)` / `Threads::Threads` — Linux websocketpp + Asio need **`-pthread`**.

**Fix in the same PR as the Dockerfile:** wrap every `_WIN32_WINNT=…` in `if(WIN32)`, and for non-Windows server targets link `Threads::Threads`.

### bcrypt on Linux

README’s `windows.h` / `ow-crypt.h` sed is **Windows/MinGW-only** ([`README.md`](README.md) L58–62). Docker will clone [`trusch/libbcrypt`](https://github.com/trusch/libbcrypt) and arrange files into `third_party/bcrypt/{src,include/bcrypt}` **without** that patch — upstream non-Windows path already includes `ow-crypt.h`. No Linux-specific source edit expected; if compile fails, only then add a small Dockerfile arrange step (not the Windows sed).

### Edge vs Auth boot order

[`WebSocketServer::run`](src/server/WebSocketServer.cpp) L792–832: both roles `listen` + start Redis bridges. Auth `registerContainer` happens in the ctor (L136–139). Edge does **not** require Auth to be registered at process start (Pub/Sub is fire-and-forget; early control msgs can drop per Step 3 MVP). Still: Compose will wait for **postgres + redis healthy**, then **auth healthy**, then start **edge** so Auth’s control inbox is subscribed before client traffic.

### CI / server-test

Unchanged. `KUNGFU_SERVER_TEST` keeps in-memory stores ([`WebSocketServer.cpp`](src/server/WebSocketServer.cpp) L58–60). Native `.\build.bat server-test` / CMake server tests stay the CI path — Compose is local/deploy tooling only.

### `.env` gitignore

Already ignored ([`.gitignore`](.gitignore) L19–20). Keep that; only extend [`.env.example`](.env.example).

```mermaid
flowchart LR
  client[Host_client_WS]
  edge[edge_SERVER_ROLE]
  auth[auth_SERVER_ROLE]
  redis[redis]
  pg[postgres]

  client -->|WS_PORT_9002| edge
  edge -->|auth_inbox_and_room_channels| redis
  auth -->|subscribe_publish| redis
  edge --> pg
  auth --> pg
```

---

## Sequenced deliverables

### 1) CMake Linux enablement (testable without Docker)

Edit [`CMakeLists.txt`](CMakeLists.txt):

- `find_package(Threads REQUIRED)` once server deps exist.
- Gate `_WIN32_WINNT=0x0601` with `if(WIN32)` on `hiredis_vendored`, `KungFuChessServer`, `KungFuChessServerTests` (and graphics targets for consistency while touching the file — still no graphics image).
- `target_link_libraries(... Threads::Threads)` on server (+ server-tests) when `NOT WIN32`.

**Verify:** on a Linux machine or later in Docker build stage — `cmake && cmake --build . --target KungFuChessServer`.

### 2) `.dockerignore` + multi-stage `Dockerfile`

Add [`.dockerignore`](.dockerignore): exclude `/build`, `/OpenCV_451`, host `/third_party`, `.git` (optional keep shallow), logs, IDE junk — keep sources, `CMakeLists.txt`, `include/`, `src/`, `assets/` only if needed (sounds are Win32-stubbed on Linux — **omit assets from runtime**).

**Build stage** (`debian:bookworm-slim`):

- `apt-get`: `g++`, `cmake`, `make`, `git`, `ca-certificates`, `libpq-dev`, plus header-only packages:
  - **`libwebsocketpp-dev`** (bookworm has it — confirmed; header-only)
  - **`nlohmann-json3-dev`** (header-only)
- **Do not** apt-install Asio for the server image: bookworm’s Asio is not guaranteed to be **1.28.0**, and CMake/`README` pin that tag because newer Asio drops APIs websocketpp still calls (`expires_from_now`).
- Git-clone / arrange only what still needs a local tree:
  - **`asio`** → `git clone --depth 1 --branch asio-1-28-0` into `third_party/asio` (path must match [`CMakeLists.txt`](CMakeLists.txt) `ASIO_DIR=…/asio/asio/include`)
  - **`hiredis`** → clone into `third_party/hiredis` (compiled C; keep vendored CMake target, not apt)
  - **`bcrypt`** → clone `trusch/libbcrypt`, arrange into `third_party/bcrypt/{src,include/bcrypt}` (same file set as README, **no Windows sed**)
- Bridge apt headers into the paths CMake already probes (`EXISTS third_party/…`) via symlinks in the Dockerfile — avoids changing native Windows `third_party/` clone workflow:
  - `third_party/websocketpp/websocketpp` → `/usr/include/websocketpp`
  - `third_party/json/single_include/nlohmann` → `/usr/include/nlohmann`
- `cmake -S . -B /build -DCMAKE_BUILD_TYPE=Release` && build `KungFuChessServer` only.

**Runtime stage** (`debian:bookworm-slim`):

- `apt-get install --no-install-recommends libpq5` (prefer package over hand-copying `.so`s).
- Copy `/build/KungFuChessServer` → `/app/KungFuChessServer`.
- `mkdir -p /app/logs`; non-root user (`kungfu`); `WORKDIR /app`; `EXPOSE 9002`.
- `ENTRYPOINT ["/app/KungFuChessServer"]` (role entirely via env).

**Standalone verify (before compose):**

```bash
docker build -t kungfu-server .
# against host or throwaway containers for PG/Redis:
docker run --rm --env-file .env -e SERVER_ROLE=monolith -e WS_PORT=9002 -p 9002:9002 kungfu-server
```

(Use monolith only for this one-shot image smoke; Compose never defines a monolith service.)

### 3) `docker-compose.yml` (four services)

| Service | Image / role | Notes |
|---------|----------------|-------|
| `postgres` | `postgres:16` | `POSTGRES_*` from `.env`; volume for data; healthcheck `pg_isready` |
| `redis` | `redis:7` | healthcheck `redis-cli ping` |
| `auth` | build Dockerfile | `SERVER_ROLE=auth`, `CONTAINER_ID=auth-1`, `REDIS_URL=redis://redis:6379`, `USERS_DATABASE_URL=…@postgres:5432/…`, `SESSION_TICKET_SECRET`, internal `WS_PORT=9003` (not published) |
| `edge` | same image | `SERVER_ROLE=edge`, `CONTAINER_ID=edge-1`, `AUTH_CONTAINER_ID=auth-1`, same Redis/PG/secret, `WS_PORT=9002`, **ports: `"9002:9002"`** |

Dependencies:

- `auth` / `edge`: `depends_on` postgres + redis with `condition: service_healthy`.
- `edge`: also `depends_on: auth` with `condition: service_healthy` (TCP prove Auth listened — see below).

Both `auth` and `edge` need Postgres (Edge performs AUTH via `PostgresUserRepository` in ctor).

Healthchecks:

- postgres / redis: as above.
- auth / edge: **TCP on `$WS_PORT`** (no HTTP `/health` until Step 6). e.g. `CMD` using bash `/dev/tcp/127.0.0.1/$WS_PORT` or `nc -z`.

`env_file: .env` on auth/edge; role-specific vars set in `environment:` so they override any accidental host defaults.

### 4) Env / docs

Update [`.env.example`](.env.example):

- Compose-oriented comments: hostnames `postgres` / `redis` when running under Compose; local defaults stay for native Windows runs.
- Document required secrets: `SESSION_TICKET_SECRET`, `POSTGRES_PASSWORD` (and matching URI user/pass in `USERS_DATABASE_URL`).
- Note: copy to `.env` (already gitignored); never commit secrets.

Update [`README.md`](README.md) short “Docker Compose” section: build, `docker compose up`, connect client to `ws://127.0.0.1:9002`. Point at existing smoke semantics; optional note that [`scripts/smoke-edge-auth.ps1`](scripts/smoke-edge-auth.ps1) remains the Windows native dual-process helper.

Sync structure notes in [`.cursor/rules/agents.mdc`](.cursor/rules/agents.mdc), [`AGENTS.md`](AGENTS.md), [`.cursor/rules/architecture.mdc`](.cursor/rules/architecture.mdc): Docker Compose = Step 4 local multi-process deploy; CI still monolith/`server-test`.

### 5) Explicit non-goals

- No graphics image/service.
- No monolith Compose service.
- No HTTP health endpoint, K8s, heartbeat/TTL (later roadmap).
- No change to `server-test` / in-memory CI path.

---

## Implementation order (each step leaves something runnable)

1. CMake Win32-gate + Threads → Linux-capable CMake.
2. `.dockerignore` + `Dockerfile` → `docker build` produces `KungFuChessServer`.
3. Manual `docker run` against reachable Postgres+Redis (monolith env) → binary + libpq + env wiring proven.
4. `docker-compose.yml` + `.env.example` updates → full auth/edge stack; host client hits edge `:9002`.
5. Docs / agents sync.
