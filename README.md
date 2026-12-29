# Kung Fu Chess

C++17 real-time chess game with a console (scripted stdin) mode and an interactive graphics window.

## Requirements

- **Console / engine tests:** C++17 compiler (`g++` from MSYS2/MinGW, or MSVC)
- **Graphics mode / graphics tests:** MSVC + bundled `OpenCV_451` in the project root (course starter pack)

## Build & Run

```powershell
.\build.bat              # build and run the console app (local/offline authoritative play)
.\build.bat test         # engine + STL graphics helper tests
.\build.bat graphics     # online OpenCV client only (no GameEngine; requires MSVC + OpenCV_451)
.\build.bat graphics-test  # OpenCV graphics unit tests
.\build.bat server       # WebSocket game server on port 9002 (see deps below)
```

**Binaries:** `KungFuChess.exe` (console/stdin) owns the full `GameEngine`. `KungFuChessGraphics.exe` is online-only (WebSocket + remote state). `KungFuChessServer.exe` is the authoritative server. Shared logic: `protocol/` DTOs and `RuleEngine` (via `libkfc_rules.a` / CMake `kfc_rules`).

Console app with input from a file:

```powershell
Get-Content input.txt | .\build\KungFuChess.exe
```

## Input protocol (console)

1. Board rows until a `Board:` marker (tokens: `.`, `wK`, `bQ`, …)
2. `Commands:` section — `click X Y`, `jump X Y`, `wait MS`, `print board`

Errors are printed to stdout (e.g. `ERROR UNKNOWN_TOKEN`, `ERROR ROW_WIDTH_MISMATCH`).

## Server dependencies

Libs under `third_party/` (not committed). Clone / download once from the project root:

```powershell
mkdir third_party -Force
git clone --depth 1 https://github.com/zaphoyd/websocketpp.git third_party/websocketpp
git clone --depth 1 --branch asio-1-28-0 https://github.com/chriskohlhoff/asio.git third_party/asio
git clone --depth 1 https://github.com/nlohmann/json.git third_party/json

# Portable bcrypt (Openwall crypt_blowfish + wrapper; https://github.com/trusch/libbcrypt)
git clone --depth 1 https://github.com/trusch/libbcrypt.git third_party/_libbcrypt
New-Item -ItemType Directory -Force -Path third_party/bcrypt/include/bcrypt, third_party/bcrypt/src | Out-Null
Copy-Item third_party/_libbcrypt/LICENSE third_party/bcrypt/
Copy-Item third_party/_libbcrypt/include/bcrypt/bcrypt.h,
         third_party/_libbcrypt/include/bcrypt/crypt.h,
         third_party/_libbcrypt/include/bcrypt/crypt_blowfish.h,
         third_party/_libbcrypt/include/bcrypt/crypt_gensalt.h,
         third_party/_libbcrypt/include/bcrypt/ow-crypt.h third_party/bcrypt/include/bcrypt/
Copy-Item third_party/_libbcrypt/src/bcrypt.c,
         third_party/_libbcrypt/src/crypt_blowfish.c,
         third_party/_libbcrypt/src/crypt_gensalt.c,
         third_party/_libbcrypt/src/wrapper.c third_party/bcrypt/src/
# MinGW/Windows: declare crypt_rn / crypt_gensalt_rn (upstream only includes ow-crypt.h on non-Windows)
(Get-Content third_party/bcrypt/src/bcrypt.c -Raw) -replace `
  '(#include "../include/bcrypt/bcrypt.h"\r?\n)\r?\n#include <windows.h>', `
  "`$1#include `"../include/bcrypt/ow-crypt.h`"`n`n#include <windows.h>" |
  Set-Content third_party/bcrypt/src/bcrypt.c -NoNewline
Remove-Item -Recurse -Force third_party/_libbcrypt

# hiredis (sync Redis client for Step 2 routing)
git clone --depth 1 https://github.com/redis/hiredis.git third_party/hiredis

# PostgreSQL client (libpq) — required for the server (PostgresUserRepository).
# MSYS2 MinGW: pacman -S mingw-w64-x86_64-postgresql
# Or set LIBPQ_ROOT to a prefix with include/libpq-fe.h and lib/libpq*.
# Official installer: https://www.postgresql.org/download/windows/
# Runtime: ensure libpq.dll (+ OpenSSL deps) are on PATH or next to the exe
# (build.bat prepends LIBPQ_HOME\bin when launching the server / server-test).
```

Also run a PostgreSQL **server** and create the users DB (see `USERS_DATABASE_URL` in `.env.example`). Copy `.env.example` → `.env`.

Production `.\build.bat server` also needs a reachable Redis (`REDIS_URL`, default `redis://127.0.0.1:6379`) and `SESSION_TICKET_SECRET`. `.\build.bat server-test` uses in-memory routing and does not require Redis.

> Pin **Asio 1.28.0** (`asio-1-28-0`). Newer Asio removed APIs that websocketpp still calls (`expires_from_now`). No Boost required.

Expected include / source roots used by the build:

| Dependency | Path |
|------------|------|
| websocketpp | `third_party/websocketpp` |
| Asio standalone 1.28 (no Boost) | `third_party/asio/asio/include` |
| nlohmann/json | `third_party/json/single_include` |
| bcrypt (vendored C) | `third_party/bcrypt/src/*.c` + `include/bcrypt/` |
| hiredis (vendored C) | `third_party/hiredis` |
| libpq (PostgreSQL client) | `LIBPQ_ROOT` or `C:\msys64\mingw64` (MSYS2 `mingw-w64-x86_64-postgresql`) |

Then:

```powershell
.\build.bat server
```

Listens on **port 9002**. Flow: connect → `AUTH <username> <password>` (register-or-login, bcrypt + PostgreSQL) → `PLAY` / rooms → play. Users and ratings live in PostgreSQL (`USERS_DATABASE_URL`, fallback `postgresql://localhost:5432/kungfu_users`; rating starts at 1200; ELO K=32 on `GameEnded`). Optional integration test: set `KFC_PG_TEST_URL` then `.\build.bat server-test`.

**Step 3 Edge / Auth (optional split):** same `KungFuChessServer.exe`, role via `SERVER_ROLE`:

| Role | Env | Role |
|------|-----|------|
| `monolith` (default) | — | Single process; used by CI / `server-test` |
| `auth` | `CONTAINER_ID`, `REDIS_URL` | Matchmaking + rooms + tick; no client traffic needed |
| `edge` | `CONTAINER_ID`, `AUTH_CONTAINER_ID`, `REDIS_URL`, `WS_PORT` | Client WebSockets; relays PLAY/rooms/moves over Redis |

Manual dual-process smoke: `.\scripts\smoke-edge-auth.ps1` (prints commands; `-Start` launches Auth+Edge). Gated Redis ITs: set `KFC_REDIS_TEST_URL` then `.\build.bat server-test`.

### Docker Compose (Step 4)

Local multi-process stack (no graphics client image): **postgres** + **redis** + **auth** + **edge**.

1. Copy `.env.example` → `.env` and set `SESSION_TICKET_SECRET` + `POSTGRES_PASSWORD` (must match the password in any native `USERS_DATABASE_URL` you use).
2. From the repo root:

```powershell
docker compose up --build
```

3. Connect a client to `ws://127.0.0.1:9002` (edge). Auth listens internally on `9003` (not published).

Compose sets `SERVER_ROLE` / `CONTAINER_ID` / `AUTH_CONTAINER_ID` and rewrites Redis/Postgres hostnames to the service names `redis` / `postgres`. CI / `.\build.bat server-test` stays native with `SERVER_ROLE=monolith` and in-memory routing — Compose is not required for tests.

Image build (`Dockerfile`): Debian bookworm multi-stage; apt for `libwebsocketpp-dev` + `nlohmann-json3-dev` + `libpq-dev`; git-clones pinned Asio 1.28.0, hiredis, and bcrypt inside the build stage.

**Wire protocol (hybrid):**

- Client → server (plain text): `AUTH user pass`, then `WMe2e4`, `BJe7`, `WAIT 100`, `STATE`
- Server → client (JSON): `auth_required` / `auth_ok`, board snapshot, motions, rests, Bus event payloads

## Project structure

```
include/
├── model/       Board, Piece, Position, GameState
├── rules/       IPieceRules strategies, RuleEngine
├── realtime/    Motion, Rest, RealTimeArbiter
├── engine/      GameEngine
├── io/          BoardParser, BoardPrinter
├── input/       Controller, BoardMapper
├── graphics/    Animation, PieceVisual, BoardLayout, …
├── view/        Img (OpenCV wrapper), Renderer
├── texttests/   ScriptParser, ScriptRunner
├── bus/         EventBus (Observer), GameEvent, subscribers
├── protocol/    Algebraic, CommandParser, StateSerializer (JSON)
├── server/      GameSession, WebSocketServer
├── client/      WebSocketClient, RemoteStateSource, ClientApplication, …
├── App.h

src/             mirrors include/ + main.cpp + client_main.cpp + server_main.cpp
assets/          board.png (background), piece sprites, configs, board.csv
third_party/     websocketpp, asio, nlohmann/json, bcrypt, hiredis (cloned locally); libpq external
tests/           unit tests
build.bat        primary Windows build script
CMakeLists.txt   optional CMake build (Linux-capable; used by Docker)
Dockerfile       multi-stage image for KungFuChessServer
docker-compose.yml  Step 4: postgres + redis + auth + edge
```

## Assets

Game art lives under `assets/`:

- `assets/board.png` — board background
- `assets/pieces/` — per-piece state sprites (`idle`, `move`, `jump`, `long_rest`, `short_rest`), `config.json`, and `board.csv`
- `assets/sounds/` — WAV cues for select / deselect / move / jump / capture / promote / game_end / game_start (see `assets/sounds/README.txt`)

These files are tracked in git. OpenCV itself (`OpenCV_451/`) is **not** committed — download it separately from the course starter.

## Architecture

Dependencies point inward only:

```
main/App → input/view/io → engine → rules/realtime → model
```

Graphics stack:

```
client_main → client/ClientApplication → RemoteStateSource + graphics + view(Renderer/Img)
```

Server stack (reuses the same `GameEngine`; does not fork game logic):

```
server_main → WebSocketServer → protocol + GameSession → GameEngine
                              → EventBus (Observer) → MoveLog / Sound / …
```

OpenCV is used **only** inside `view/Img`. All other graphics code goes through the `Img` API.

## Graphics controls

- Left click: select / move (via `Controller`)
- Jump: as wired in the graphics app
- ESC / Q or close the window: quit

After a move, pieces take a long rest; after a jump, a short rest (visual overlays + rest animations).
When the king is captured, graphics shows a centered **GAME OVER** overlay and plays `game_end`.
