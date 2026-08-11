# Kung Fu Chess — Agent Instructions

> **Cursor:** Primary instructions live in [`.cursor/rules/agents.mdc`](.cursor/rules/agents.mdc) (`alwaysApply: true`).
> Cursor Agent loads that rule automatically — keep both files in sync when editing.

C++17 console game that reads board setup and commands from stdin.

## Layout

```
include/
├── model/       Board, Piece, Position, GameSnapshot (DTO); GameState class in engine/
├── rules/       IPieceRules strategies (one *Rules.{h,cpp} per piece), RuleEngine
├── realtime/    Motion, MotionView, Rest, RestView, RealTimeArbiter
├── engine/      GameEngine, GameState (aggregate)
├── io/          BoardParser, BoardPrinter (IBoardPrinter)
├── input/       Controller, BoardMapper
├── graphics/    Animation, AnimationLoader, AnimationCache (AnimationSpec), BoardLayout, PieceVisual, IFrameStateSource
├── view/        Img (OpenCV wrapper), Renderer
├── client/      WebSocketClient, InboundMessageQueue, SessionBootstrap, RemoteStateSource, RemoteBoardInput, IMatchmaker, ClientApplication
├── texttests/   ScriptParser (IScriptSource), ScriptRunner, ScriptCommand
├── bus/         EventBus (Observer), GameEvent, MoveLog/Sound/MoveHistory/Rating subscribers
├── auth/        AuthController → UserService → IUserRepository (PostgresUserRepository); PasswordHasher (bcrypt), Elo
├── protocol/    Algebraic, CommandParser, StateSerializer, StateDeserializer
├── server/      GameSession, MatchRoom, MatchQueue, ConnectionRegistry, MatchCoordinator, RoomManager, WebSocketServer
├── server/redis/ Step 2–3: ports + in-memory fakes + GameAllocator; production `RedisClient`/`RedisRoutingStore`/`RedisSessionTicketStore`/`RedisMatchmakingQueue` (hiredis **sync** commands); Step 3 `RedisClient::publish` + `RedisSubscriber` (dedicated SUBSCRIBE connection)
├── util/        Logger; Env; BlockingWorkQueue (hiredis/bcrypt/DB offload + Asio completion posting deferred to **Step 5**)
├── App.h        Composition root (console)

src/             mirrors include/ paths + main.cpp + client_main.cpp + server_main.cpp
third_party/     websocketpp, asio, nlohmann/json, bcrypt (see README); libpq external
build.bat        primary Windows build script
CMakeLists.txt   optional CMake build
.cursor/rules/   Cursor MDC rules (agents.mdc = entry point)
```

> Legacy `Board.h`/`Board.cpp`, `Game.h`/`Game.cpp`, and `MoveRules.h`/`MoveRules.cpp`
> have been removed. `src/main.cpp` is the composition root; it constructs the concrete `ScriptParser`
> (an `IScriptSource`) and `BoardPrinter` (an `IBoardPrinter`), injects them into `ScriptRunner` by const
> reference, then calls `ScriptRunner::run(std::cin, std::cout)`, which parses the `Board:`/`Commands:`
> protocol and replays it against the `model/rules/realtime/engine/input/io` layers.
> `src/server_main.cpp` hosts the WebSocket server (`ConnectionRegistry` + `MatchCoordinator`/`MatchQueue` → `RoomManager`/`MatchRoom` → `GameSession` + `EventBus` over existing `GameEngine`).
> Clients `AUTH username password`, then `PLAY` to enter ELO±100 matchmaking (60s timeout → `match_not_found`).
> A match creates a `MatchRoom` with seats W/B (earlier waiter = White). Multiple concurrent matches are supported.
> Private rooms: `CREATE_ROOM [code]` / `JOIN_ROOM <code>` / `LEAVE_ROOM` (waiting rooms on
> `RoomManager`; host White, joiner Black). Further `JOIN_ROOM` on a live code seats `Viewer`
> spectators on `MatchRoom` (read-only `welcome`/`state` via `appendBroadcast`; disconnect does not
> touch soft-reconnect). Graphics lobby has ROOM (Win32 dialog) + LEAVE while waiting.
> AUTH always authenticates as player (no auto-Viewer when two seats are filled) so
> JOIN/CREATE return real room errors.
> Users/ratings in PostgreSQL via `AuthController` → `UserService` → `IUserRepository` (`PostgresUserRepository`);
> `users`: `username` TEXT PK; `user_id BIGSERIAL` UNIQUE (`users_user_id_uidx`) for stable Redis identity
> (existing DBs: `ALTER … ADD COLUMN IF NOT EXISTS`). Per-match `RatingSubscriber` applies ELO on `GameEnded` through `UserService`.
> `SoundSubscriber` plays WAV cues from `assets/sounds/` (`select`, `deselect`, `move`, `jump`, `capture`, `promote`, `game_end`, `game_start`).
> Graphics online path: `client_main` (online-only client; no `GameEngine`) defaults to `ws://127.0.0.1:9002`, shell `AUTH user pass` via `SessionBootstrap`, then `RemoteStateSource` + Play + `RemoteBoardInput` for seated moves (`WMe2e4`). Local/offline play uses `KungFuChess.exe` (console stdin + full engine). `RuleEngine` is shared via `libkfc_rules` (same source, linked per target).
> Seated disconnect: server keeps the seat for 20s; opponent sees countdown and the match freezes (`awaiting_reconnect`). Re-AUTH rebinds the seat by stable `userId` (username is display-only on the seat); timeout auto-resigns via `GameEnded(disconnect_timeout)` (ELO). Graphics auto-reconnects with retained credentials (`Reconnecting` phase); Play is only for fresh matchmaking.
> Activity logging: shared `util/Logger` (`LogLevel` Info/Warn/Error) appends `[timestamp] [LEVEL] [component] message` to `logs/server.log` (owned by `WebSocketServer`) and `logs/client.log` (owned by `client_main`), mirroring each line to console; MoveLog/Sound use Info-level `tee()`.
> Ops config: `util/Env` (`loadDotEnv`, `envOr` / `envOrInt` / `envOrUint16`, `serverRole`) — `server_main` / `client_main` load root `.env` (template: `.env.example`) for infra (`WS_HOST` / `WS_PORT` / `SERVER_TICK_MS` / `USERS_DATABASE_URL` / `REDIS_URL` / `CONTAINER_ID` / `AUTH_CONTAINER_ID` / `SERVER_ROLE` / log paths / `SOUNDS_DIR`), session tickets (`SESSION_TICKET_SECRET` required / `SESSION_TICKET_TTL_S` / `SESSION_TICKET_USED_TTL_S`), and tunables (`ELO_WINDOW` / `MATCH_QUEUE_TIMEOUT_MS` / `RECONNECT_TIMEOUT_MS` / `AUTH_TIMEOUT_MS` / `BCRYPT_WORK_FACTOR` / `ELO_K` / `ELO_INITIAL_RATING`). `SERVER_ROLE=monolith|edge|auth` (default `monolith`): monolith keeps in-process rooms/matchmaking; edge/auth require `REDIS_URL` and wire seated + control-plane via Redis Pub/Sub (`AUTH_CONTAINER_ID` required on edge).
> **Convention:** In similar cases (ports, paths, timeouts, auth/ELO knobs), **use Env** — do not add bare hardcoded `constexpr` for ops/tunables; keep `kDefault*` fallbacks and update `.env.example`. Game rules, UI layout, and protocol tokens stay `constexpr`.

## Build & verify

```powershell
.\build.bat        # build and run the app (src/main.cpp composition root)
.\build.bat test   # build and run the engine test suite (includes STL graphics tests)
.\build.bat graphics  # animated board window (OpenCV via Img only; requires MSVC + OpenCV_451)
.\build.bat graphics-test  # OpenCV graphics unit tests (Animation/Cache/PieceVisual/Img/Renderer)
.\build.bat server # WebSocket server on :9002 (clone third_party deps first — see README)
.\build.bat server-test # server-layer unit tests (rooms, soft-disconnect; needs third_party)
```

`build.bat graphics` builds `src/client_main.cpp` — **online-only** OpenCV client (`RemoteStateSource`, no `GameEngine`).
`build.bat` (default) builds `KungFuChess.exe` — console stdin composition root with full `GameEngine`.
`client::ClientApplication` reads board/motion/rest state only through injected `IFrameStateSource`.

`build.bat test` also covers OpenCV-free graphics helpers (`BoardLayout`, `FileConfigSource`,
`AssetPaths`). `build.bat graphics-test` builds `KungFuChessGraphicsTests.exe` with MSVC + OpenCV
and exercises animation playback, cache DI, `PieceVisual` fallbacks, `Img`, `Renderer`, and
`FileFrameSource` against real assets under `assets/`.

Compiler flags: `-std=c++17 -Iinclude -Wall -Wextra -Wpedantic`

## Graphics dependencies

- Engine, console app, and tests: **STL only** — no third-party libraries
- Graphics: use the Qama Tech `Img` wrapper (`include/view/Img.h`, `src/view/Img.cpp`) from the course repo
- OpenCV (`OpenCV_451`) is allowed **only** inside `Img.h` / `Img.cpp` — never `#include <opencv2/...>` elsewhere
- No other graphics or rendering libraries (SDL, SFML, GLFW, etc.); all graphics code goes through the `Img` API
- `graphics/` (animation + asset loading) and `Renderer` depend on `Img` only; they never touch OpenCV types directly

## Architecture

Dependencies point inward only:

```
main/App → input/view/io → engine → rules/realtime → model
server_main → server/protocol/bus/auth → engine → rules/realtime → model
```

| Layer | Key types | Responsibility |
|-------|-----------|----------------|
| Model | `Board`, `Piece`, `Position`, `GameState` | Grid data, bounds, cell access — no I/O or rules |
| Rules | `IPieceRules`, `RuleEngine` | Per-piece move legality via Strategy pattern |
| Realtime | `Motion`, `RealTimeArbiter` | Timed movement, arrival and capture resolution |
| Engine | `GameEngine` | Orchestrates model + rules + realtime; exposes `MoveResult`, `GameSnapshot` |
| I/O | `BoardParser`, `BoardPrinter` | Parse and serialize board text |
| Input | `Controller`, `BoardMapper` | Map clicks/pixels to engine calls |
| Bus | `EventBus`, `GameEvent`, subscribers | Observer pub/sub for score/log/sound/UI/rating (`MoveMade`, `JumpMade`, `PieceCaptured`, `PiecePromoted`, `PieceSelected`, `SelectionCleared`, `GameEnded`, `ScoreUpdated`, …); graphics uses `MoveHistorySubscriber` for side-panel lines + SCORE; server uses `RatingSubscriber` for ELO; `capturePoints()` maps captured piece → material |
| Protocol | `CommandParser`, `StateSerializer`, `Algebraic` | Wire text/JSON ↔ engine calls; AUTH JSON helpers; `welcome` may include `roomId`/`userId`/`sessionTicket`; client sends `BIND_ROOM <roomId> <ticket>` on welcome when ticket present (PLAY seats) |
| Auth | `AuthController`, `UserService`, `IUserRepository` / `PostgresUserRepository`, `PasswordHasher`, `Elo` | AUTH wire → service → PostgreSQL Master via repository port; bcrypt hashes + ELO (server only). `users` table: `username` TEXT PK; `user_id BIGSERIAL NOT NULL` with unique index `users_user_id_uidx` (stable id for Redis matchmaking / routing); `AuthResult` / `ClientConn` carry `userId` |
| Server | `GameSession`, `MatchRoom`, `MatchQueue`, `ConnectionRegistry`, `MatchCoordinator`, `RoomManager`, `IRoomCommandRelay` / `LocalRoomCommandRelay` / `RedisRoomCommandRelay`, `AuthSeatCommandBridge`, `EdgeRoomUpdateBridge`, `WebSocketServer` | Network host; AUTH → PLAY or CREATE_ROOM/JOIN_ROOM/LEAVE_ROOM; thin `WebSocketServer` dispatches to registry + matchmaking + rooms; seated moves go through `IRoomCommandRelay` (Local in monolith, Redis PUBLISH on edge); Auth `PSUBSCRIBE room:*` → `handleSeatedCommandByUserId` → `PUBLISH room:{id}:updates`; Edge fans updates to local sockets; `MatchRoom` seats/spectators keyed by `userId`; `OutboundMessage` carries `userId`; `MatchQueue` (ELO±100, 60s); code-keyed waiting rooms; live-code JOIN → Viewer spectators; multi-match; auto-tick |
| Server redis | `IRoutingStore`, `IMatchmakingQueue`, `ISessionTicketStore`, `IGameAllocator`, `RedisClient`, `RedisSubscriber` (`SUBSCRIBE`/`PSUBSCRIBE`), `RoomPubSubChannels` / `RoomPubSubEnvelopes`, `RedisRoutingStore`, `RedisSessionTicketStore`, `RedisMatchmakingQueue`, in-memory fakes, `GameAllocator` | Step 2 wired: production connects `REDIS_URL`, registers `CONTAINER_ID`, AUTH/close edge routes, PLAY `createMatch` room route via Allocator, Redis tickets (NX+EX) + Redis matchmaking ZSET; hiredis **sync** commands on calling thread through Step 2. Step 3: seated Pub/Sub (`room:{id}` / `room:{id}:updates`) wired for `SERVER_ROLE=edge|auth`. CI/`KUNGFU_SERVER_TEST` uses in-memory stores (no Redis). Dequeue-on-close by `userId`; never match non-`Queued` / missing hdl; rebind does not touch the queue |
| Util | `Logger`, `Env`, `BlockingWorkQueue` | Shared activity log (`LogLevel` Info/Warn/Error) → `logs/server.log` / `logs/client.log` + console mirror; Info `tee()` for MoveLog/Sound; ops config via `loadDotEnv` / `envOr*` / `serverRole` (`SERVER_ROLE`, see `.env.example`); `BlockingWorkQueue` reserved for Step 5 hiredis/bcrypt/DB offload + Asio completion posting |
| Graphics | `Animation`, `AnimationCache`, `AnimationLoader`, `BoardLayout`, `PieceVisual` | Load/scale sprites, play named state animations, read asset layout — depends on `Img` only |
| View | `Img`, `Renderer` | `Img` wraps OpenCV (`create`, text, blit); `Renderer` composites sprites + optional White/Black history HUD — never mutate `Board` |
| Text tests | `ScriptParser`, `ScriptRunner` | Scripted stdin integration |
| App | `App`, `client::ClientApplication`, `main`, `client_main`, `server_main` | Wire layers; console, graphics client, and server entry points |

### Cross-boundary DTOs

- `MoveValidation` — rule check result (`is_valid`, `reason`)
- `MoveResult` / `MoveOutcome` — engine accept/reject (`is_accepted`, `reason`)
- `GameSnapshot` — read-only board + state for view
- `ArrivalEvent` — piece landing and capture info from arbiter
- `MotionView` — in-flight piece for view (`piece`, `from`, `to`, `progress`)
- `RestView` — post-arrival cooldown for view (`piece`, `at`, `kind`, `remaining`)

## Input format

1. Board rows until `Board:` marker (tokens like `.`, `wK`, `bQ`)
2. `Commands:` section — `click X Y`, `jump X Y`, `wait MS`, `print board`

Errors go to stdout (e.g. `ERROR UNKNOWN_TOKEN`, `ERROR ROW_WIDTH_MISMATCH`).

`jump X Y` lifts the piece at that cell airborne in place (no destination — it always returns to the same
square) for a fixed jump duration, bypassing normal per-cell travel time. It lands back down and captures
whatever occupies the square at that point (an enemy that moved in while it was airborne); it is rejected
if the cell is empty, that color already has a motion in flight, or the piece is resting.

After any landing the piece rests before it can move or jump again: **long rest** after travel,
**short rest** after jump (`piece_resting`). Graphics plays `long_rest` / `short_rest` sprites and a
diminishing yellow (long) or blue (short) cell overlay.

## Language

- All code comments, error strings, and reason codes must be in **English**
- Never write Hebrew comments in source files

## Header vs implementation (strict)

- `.h` files are **headers only**: include guards, includes, declarations, `static constexpr` constants, and defaulted special members (`= default`)
- `.cpp` files hold **all implementations** — every function and method body lives in the matching source file, never inline in the header

## Maps over switches

- Prefer `std::unordered_map` for extensible key→value tables (piece kind → rules / capture points / display names, event type → sound cue, etc.)
- Follow the `RuleEngine` pattern: register entries in a map and look up with `find`
- Reserve `switch` for small closed enum→string helpers only (e.g. `toString(GameEventType)`)

## Exception handling (throw up, catch at boundaries)

**Goal:** validate early, throw from inner layers, catch only where errors must be translated or recovered — never log-and-rethrow the same exception at every layer.

```
model / realtime / view(Img)  →  throw only (no try-catch)
         ↓ propagates
rules / engine / input        →  catch & translate to DTO status codes
         ↓ propagates (unexpected)
ScriptRunner / main           →  single catch + log + graceful exit
```

### Model & low-level layers — validation only

Applies to: `model/`, `realtime/`, low-level helpers (`BoardMapper` constructor, `Img`).

- Perform defensive checks; **throw** from `<stdexcept>` when preconditions fail:
  - `std::invalid_argument` — bad arguments, malformed tokens, inconsistent state
  - `std::out_of_range` — grid/cell bounds, invalid coordinates
  - `std::runtime_error` — I/O preconditions (e.g. unreadable stream, missing image)
- **Do not** wrap throws in try-catch here. Let exceptions propagate upward.
- **Do not** log in model/low-level code.

### No redundant catch-and-rethrow

- **Never** add `try { … } catch (const std::exception& e) { std::cerr << …; throw; }` unless local cleanup is required (RAII should handle resources).
- One exception → one log line, at the top boundary only.

### Boundary catchers — translate, don't rethrow

| Layer | Catch when | Return / action |
|-------|------------|-----------------|
| `RuleEngine::validateMove` | `Piece::fromToken` or board access fails | `MoveValidation{ false, "invalid_piece" }` |
| `PieceRules` (`pieceAt`) | token parse fails | `std::nullopt` → `isValidMove` returns `false` |
| `GameEngine::requestMove` / `requestJump` | unexpected runtime error | `MoveResult{ false, "runtime_error" }` |
| `Controller::click` / `jump` | unexpected error during input handling | `ClickResult` / `MoveResult` with `runtime_error` |
| `BoardParser` | — | prefer `BoardParseStatus` enum; throw only for unreadable streams |
| `ScriptRunner::run` | any uncaught `std::exception` | log once to `stderr`, print `ERROR RUNTIME_FAILURE` to stdout, return `false` |
| `main` / `client_main` | startup or top-level failure | log once, non-zero exit |

`GameEngine::wait` and `setup` **propagate** exceptions — `ScriptRunner` is the recovery boundary.

### Keep it simple

- No try-catch on operations that cannot realistically fail: `toString()`, basic integer math, trivial getters.
- Catch by `const std::exception&` at boundaries; do not catch `...` unless rethrowing immediately.
- Prefer `#include <stdexcept>` over custom exception types.

## When changing code

- If a change affects layout, architecture, layers, build setup, input protocol, or project conventions — update the instruction files accordingly:
  - `.cursor/rules/agents.mdc` (primary for Cursor)
  - `AGENTS.md` (keep in sync with agents.mdc)
  - Relevant `.cursor/rules/*.mdc` layer files as needed
  - **`Server_Design.md`** when a **server / high-scale architecture** decision differs from that document — and update **`architecture.mdc`** (Server design document sync) when locked-in decisions there change
- Keep changes minimal and focused on the requested task
- Place logic in the correct layer — not in `main`
- Match naming: PascalCase classes, camelCase methods
- Register piece rules by kind in the `RuleEngine` constructor map — no piece-specific branches in `validateMove`
- Prefer `std::unordered_map` over `switch` for other extensible lookups (capture points, piece names, sound cues); `switch` only for small closed enum→string helpers
- Do not add external libraries to the engine/console/tests — STL only there
- Graphics: Qama Tech `Img` only; OpenCV confined to `Img.h` / `Img.cpp` — remove any other graphics libs immediately
- Do not commit `build/` artifacts unless explicitly asked
- Register new `.cpp` files in both `build.bat` and `CMakeLists.txt`
- Do not change the stdin command protocol without explicit request
