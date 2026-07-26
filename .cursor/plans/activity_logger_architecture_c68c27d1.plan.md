---
name: Activity Logger Architecture
overview: Add a thin shared util::Logger with Info/Warn/Error levels that appends plain-text lines to logs/server.log / logs/client.log while mirroring the same line to console. Composition roots own the Logger; bus subscribers keep std::ostream& via a thread-safe Info-level tee.
todos:
  - id: util-logger
    content: Add include/util/Logger.h + src/util/Logger.cpp (LogLevel, append, mutex, session separator, create_directories, log + Info tee); register in build.bat / CMakeLists
    status: completed
  - id: server-wire
    content: Own Logger in WebSocketServer; tee into RoomManager MoveLog/Sound; convert WebSocketServer/RoomManager/UserService/RatingSubscriber/server_main call sites with levels
    status: completed
  - id: client-wire
    content: Own Logger in graphics_main; pass into GraphicsApplication/SessionBootstrap/client+offline input paths; convert listed call sites with levels
    status: completed
  - id: docs-verify
    content: Update AGENTS.md / architecture rules for util/Logger + logs/; run server-test and smoke
    status: completed
isProject: false
---

# Activity Logger — Architecture (Step 2 + levels addendum)

## Placement and shape

New shared utility (both binaries, not under `server/` or `client/`):

- [`include/util/Logger.h`](include/util/Logger.h)
- [`src/util/Logger.cpp`](src/util/Logger.cpp)

Rationale: server and graphics are separate processes; one class, two instances, two files (`logs/server.log`, `logs/client.log`). `util/` sits outside game layers so `auth/`, `bus/`, `server/`, and `client/` may depend on it without violating inward dependencies. Register `src/util/Logger.cpp` in [`build.bat`](build.bat) server + graphics targets and [`CMakeLists.txt`](CMakeLists.txt).

**Levels (no Debug — no call sites warrant it):**

```cpp
enum class LogLevel { Info, Warn, Error };
```

Rendered fixed-width in the line as `INFO` / `WARN` / `ERROR` (four characters) so columns stay aligned.

**Line format:**

```text
[timestamp] [LEVEL] [component] message
```

Example: `[2026-07-26 12:00:00] [INFO] [Auth] Player alice authenticated (rating 1200)`

**Minimal API (headers declare only; bodies in `.cpp`):**

| Member | Role |
|--------|------|
| `explicit Logger(const std::string& path)` | `create_directories` on parent (same pattern as [`UserRepository.cpp` 19–23](src/auth/UserRepository.cpp)), open `std::ofstream` in **append**, write one session-separator line, then ready |
| `void log(LogLevel level, const std::string& component, const std::string& message, std::ostream& console = std::cout)` | Under `std::mutex`: format `[timestamp] [LEVEL] [component] message\n`, write file + flush, mirror identical line to `console`. Call sites that were `std::cerr` pass `std::cerr` as the console arg; Info/Warn default to `std::cout` |
| `std::ostream& tee(const std::string& component)` | Returns a `TeeStream` bound to this Logger + component at **fixed `LogLevel::Info`**; each flushed line becomes `log(Info, component, line)`. No per-line level through the ostream interface (see tee decision below) |
| destructor | close file |

Timestamp: local wall clock, fixed plain format (e.g. `YYYY-MM-DD HH:MM:SS`). Mutex guards all file writes (websocketpp multi-thread handlers — [`WebSocketServer.cpp`](src/server/WebSocketServer.cpp) 22–26).

**No level-based filtering** — every level always writes to both file and console. Verbosity flags out of scope (flagged below).

**Not a singleton.** One owned instance per process; passed by reference (matches how `RoomManager` already receives `std::ostream&` for move/sound — [`RoomManager.cpp` 69–75](src/server/RoomManager.cpp)).

### Tee level decision (fixed Info)

What subscribers write today:

```5:25:src/bus/MoveLogSubscriber.cpp
void MoveLogSubscriber::onEvent(const GameEvent& event) {
    out_ << "[move-log] " << toString(event.type);
    ...
    out_ << '\n';
}
```

```56:63:src/bus/SoundSubscriber.cpp
void SoundSubscriber::onEvent(const GameEvent& event) {
    ...
    out_ << "[sound] trigger=" << it->second << '\n';
    playCue(it->second);
}
```

Neither path writes rejection/error cases to the stream (Sound returns early with no `out_` write when there is no cue). Content is pure activity → **`tee(component)` always logs at `Info`**. No per-line level plumbing on the ostream.

```mermaid
flowchart LR
  subgraph serverProc [Server process]
    SM[server_main] --> L1["Logger logs/server.log"]
    L1 --> WSS[WebSocketServer]
    WSS --> RM[RoomManager]
    L1 -->|tee Info MoveLog Sound| RM
    WSS -->|Logger ref| US[UserService ELO Info]
    WSS -->|Logger ref| RS[RatingSubscriber Error]
  end
  subgraph clientProc [Graphics process]
    GM[graphics_main] --> L2["Logger logs/client.log"]
    L2 --> GA[GraphicsApplication]
    L2 --> SB[SessionBootstrap activity]
    L2 --> ClientObjs[RemoteBoardInput RemoteStateSource WebSocketClient IBoardInput]
  end
```

## Initialization

**Server**

- Prefer **member of `WebSocketServer`** with default path `"logs/server.log"` so `WebSocketServer server;` in [`server_main.cpp`](src/server_main.cpp) stays a one-liner (mirrors db default — [`WebSocketServer.h` 57](include/server/WebSocketServer.h)).
- Session separator written in `Logger` ctor before `run()`.
- Replace ctor wiring [`WebSocketServer.cpp` 15](src/server/WebSocketServer.cpp) `roomManager_(..., std::cout, "assets/sounds", std::cout)` with `logger_.tee("MoveLog")` / `logger_.tee("Sound")`.
- **Final wiring choice:** `RoomManager` keeps `(moveLogOut, soundsDir, soundOut)` for bus subscribers; add nullable `Logger* logger` for direct RoomManager prints. Tests pass `nullptr` + ostringstreams ([`RoomManagerWaitingTest.cpp` 69–71](tests/RoomManagerWaitingTest.cpp)); production passes `&logger_`.

**Client**

- Construct at start of [`graphics_main.cpp` `main`](src/graphics_main.cpp) with `"logs/client.log"` (online and offline).
- Pass `Logger&` into `runOnline` / `runOffline` and down into constructors that currently print.
- Interactive shell prompts (`"> "`, “Enter: AUTH…”) stay on injected `std::ostream& out` only ([`SessionBootstrap.cpp` 68–71](src/client/SessionBootstrap.cpp)); logger records connect / auth success / auth failure, not the prompt character.

**Out of scope binaries:** [`main.cpp`](src/main.cpp) / [`ScriptRunner`](src/texttests/ScriptRunner.cpp) — no `logs/client.log`.

## Path handling

Follow [`UserRepository` precedent](src/auth/UserRepository.cpp) 19–23: `std::filesystem::create_directories` on the parent of the log path inside `Logger` ctor. Paths relative to CWD (same as `data/users.db`).

## Level assignment rules

| Level | When |
|-------|------|
| **Info** | Normal activity: connect, auth success, match/room created, moves, sound cues, ELO updates, UI help text |
| **Warn** | Recoverable / expected-notable outcomes: queue timeout (`match_not_found`), AUTH rejection reasons (`bad_password`, etc.), move/jump rejected or encoding failed, click ignored |
| **Error** | Former `std::cerr` sites: send failures, AUTH exceptions, fatal startup, RatingSubscriber failures, WebSocket I/O thread errors |

Note: wire-only rejections (`already_searching`, `room_not_found`, `room_full`, `viewer_readonly`, `invalid_room_code`) that today only go to the client via `serializeErrorJson` with **no console print** stay out of the convert list (no new prints invented). When a catalogued console/log site carries those reasons (e.g. SessionBootstrap “AUTH failed: bad_password”, client “Server error: …”), assign **Warn**.

## Call sites to convert

Each site → one `logger.log(level, component, message[, console])` (or Info tee for bus). Do **not** leave a duplicate bare `std::cout`/`std::cerr` beside it.

### Server — [`src/server/WebSocketServer.cpp`](src/server/WebSocketServer.cpp)

| Lines | Level | Component | Notes |
|------:|-------|-----------|-------|
| 38 | Error | `Send` | was `cerr` — send failed |
| 53–54 | Info | `Connection` | client connected |
| 68–69 | Info | `Room` | disconnect while waiting → cancel |
| 75–77 | Info | `Match` | soft-disconnect window |
| 79–80 | Info | `Match` | double-disconnect teardown |
| 82–84 | Info | `Match` | disconnect after game over |
| 88–89 | Info | `Spectator` | viewer leave |
| 116–117 | Info | `Auth` | seat rebind |
| 132–133 | Info | `Auth` | authenticated |
| 135 | Error | `Auth` | was `cerr` — AUTH exception |
| 218–219 | Info | `Matchmaking` | entered queue |
| 263 | Warn | `Matchmaking` | queue timeout → `match_not_found` (expected) |
| 281–288 | Info | `Server` | listen / help banner |
| 294 | Error | `Server` | was `cerr` — run failed |

Plus ctor line 15: wire Info tees instead of raw `std::cout`.

### Server — [`src/server/RoomManager.cpp`](src/server/RoomManager.cpp)

| Lines | Level | Component | Notes |
|------:|-------|-----------|-------|
| 184–185 | Info | `Match` | match created W vs B |
| 237–238 | Info | `Room` | CREATE waiting |
| 280–281 | Info | `Spectator` | live-code JOIN as viewer |
| 300–301 | Info | `Room` | waiting room → match started |
| 340 | Info | `Room` | LEAVE / host cancel |

**Confirmed silent (do not invent):** [`removeSpectator` 357–363](src/server/RoomManager.cpp); [`detachSpectators` 102–116](src/server/RoomManager.cpp) / [`eraseRoom` 127–134](src/server/RoomManager.cpp).

### Server — bus / auth

| File | Lines | Level | Component | Wiring |
|------|------:|-------|-----------|--------|
| [`MoveLogSubscriber.cpp`](src/bus/MoveLogSubscriber.cpp) | 4–25 | Info | `MoveLog` | API unchanged; production `ostream` = `logger.tee("MoveLog")` (fixed Info) |
| [`SoundSubscriber.cpp`](src/bus/SoundSubscriber.cpp) | 62 | Info | `Sound` | `logger.tee("Sound")` (fixed Info) |
| [`UserService.cpp`](src/auth/UserService.cpp) | 57–59 | Info | `ELO` | inject `Logger*` nullable; production non-null |
| [`RatingSubscriber.cpp`](src/bus/RatingSubscriber.cpp) | 31, 38 | Error | `Rating` | was `cerr`; inject `Logger*` nullable |
| [`server_main.cpp`](src/server_main.cpp) | 10 | Error | `Server` | fatal; Logger if already constructed, else cerr-only for ctor-before-Logger failures |

### Client — graphics / online

| File | Lines | Level | Component | Notes |
|------|------:|-------|-----------|-------|
| [`graphics_main.cpp`](src/graphics_main.cpp) | 97 | Error | `Auth` | AUTH failed before window (was `cerr`); skip `--help` 47–49 |
| [`graphics_main.cpp`](src/graphics_main.cpp) | 134 | Error | `App` | top-level exception (was `cerr`) |
| [`SessionBootstrap.cpp`](src/client/SessionBootstrap.cpp) | 24 | Info | `Auth` | Connecting to ws://… |
| [`SessionBootstrap.cpp`](src/client/SessionBootstrap.cpp) | 105–106 | Info | `Auth` | Authenticated as … |
| [`SessionBootstrap.cpp`](src/client/SessionBootstrap.cpp) | 110–111 | Warn | `Auth` | AUTH failed: reason (e.g. `bad_password`); skip prompts 68–71, 81 |
| [`RemoteStateSource.cpp`](src/client/RemoteStateSource.cpp) | 176 | Error | `Reconnect` | was `cerr` |
| [`RemoteStateSource.cpp`](src/client/RemoteStateSource.cpp) | 281 | Warn | `Server` | was `cerr` but carries server rejection/`error` reasons → Warn |
| [`WebSocketClient.cpp`](src/client/WebSocketClient.cpp) | 101, 144 | Error | `WebSocket` | was `cerr`; I/O thread — mutex required |
| [`RemoteBoardInput.cpp`](src/client/RemoteBoardInput.cpp) | 128, 160, 167, 174 | Info | `Input` | selection / clear |
| [`RemoteBoardInput.cpp`](src/client/RemoteBoardInput.cpp) | 146, 190 | Info | `Input` | sent jump/move |
| [`RemoteBoardInput.cpp`](src/client/RemoteBoardInput.cpp) | 142, 185 | Warn | `Input` | jump/move encoding failed |
| [`IBoardInput.cpp`](src/graphics/IBoardInput.cpp) | 44, 76, 88, 96 | Info | `Input` | offline select / clear / accept |
| [`IBoardInput.cpp`](src/graphics/IBoardInput.cpp) | 52 | Info | `Input` | jump accepted |
| [`IBoardInput.cpp`](src/graphics/IBoardInput.cpp) | 65, 109, 116 | Warn | `Input` | jump/move rejected, click ignored |
| [`GraphicsApplication.cpp`](src/GraphicsApplication.cpp) | 194, 199, 204–209, 281, 293, 302 | Info | `UI` | room/play/help/close |

### Explicitly excluded

- [`main.cpp`](src/main.cpp), [`ScriptRunner.cpp`](src/texttests/ScriptRunner.cpp) — console protocol binary
- websocketpp access-channel logs ([`WebSocketServer.cpp` 18–21](src/server/WebSocketServer.cpp)) — not routed through `Logger`
- New prints for currently silent spectator mass-detach or wire-only reject reasons with no console line today

## Docs / agents touch (implementation step later)

When implementing: update [`AGENTS.md`](AGENTS.md) / [`.cursor/rules/agents.mdc`](.cursor/rules/agents.mdc) / [`architecture.mdc`](.cursor/rules/architecture.mdc) with `util/Logger` (`LogLevel`, `logs/*.log`) — only in Step 3+.

## Flagged (out of scope — not designed here)

- Log rotation / size limits
- Level-based filtering / verbosity flags (every level always writes file + console)
- Crash durability beyond write + flush each line under the mutex

## Implementation order (for Step 3 approval)

1. Add `util/Logger` (`LogLevel` + format + tee@Info) + build registration
2. Server: own Logger in `WebSocketServer`, wire tees + convert listed prints with levels
3. Client: own Logger in `graphics_main`, thread `Logger&`/`Logger*` into listed types, convert prints with levels
4. Sync agent docs; run `server-test` + smoke server/graphics
