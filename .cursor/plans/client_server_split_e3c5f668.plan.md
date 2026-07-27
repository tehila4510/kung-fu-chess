---
name: Client Server Split
overview: Remove GameEngine and all offline-graphics glue from the online graphics client binary; keep local play only via the existing console target (KungFuChess.exe). Introduce CMake/build.bat static libraries (model, rules) so RuleEngine is one source compiled per toolchain, and split protocol/server/client link sets cleanly.
todos:
  - id: purge-headers-delete-local
    content: Purify IBoardInput.h / IFrameSideEffects.h; delete LocalEngineStateSource, LocalBoardInput, LocalFrameSideEffects, runOffline/--offline; split GameSnapshot.h / engine/GameState.h
    status: completed
  - id: slim-graphics-target
    content: Replace GRAPHICS_ENGINE_SOURCES with GRAPHICS_CLIENT_SOURCES (no GameEngine/RealTimeArbiter/Controller/GameState.cpp)
    status: completed
  - id: cmake-static-libs
    content: Add libkfc_model, libkfc_rules, libkfc_engine, protocol libs; retarget server/console/graphics executables
    status: completed
  - id: buildbat-refactor
    content: Refactor build.bat with shared source variables; dual-toolchain compile for rules; add symbol audit
    status: completed
  - id: verify-and-docs
    content: Run full build matrix + dumpbin check; update AGENTS.md, README, agents.mdc
    status: completed
isProject: false
---

# Client/Server Binary Separation Plan

## Current state (baseline)

The repo is **logically** client/server but **physically** builds one fat graphics binary that links the full engine for `--offline`:

```mermaid
flowchart TB
  subgraph today [Today - KungFuChessGraphics.exe]
    GM[graphics_main.cpp]
    GA[GraphicsApplication]
    Online[runOnline path]
    Offline[runOffline path]
    GE[GameEngine.cpp]
    RTA[RealTimeArbiter.cpp]
    Local[LocalEngineStateSource / LocalBoardInput / LocalFrameSideEffects]
    GM --> Online
    GM --> Offline
    Offline --> GE
    Offline --> Local
    Online --> Remote[RemoteStateSource / RemoteBoardInput]
    Remote --> RE[RuleEngine.cpp]
    GA --> Online
    GA --> Offline
  end
```

**Target end state:**

```mermaid
flowchart TB
  subgraph console [KungFuChess.exe - console]
    Main[src/main.cpp + ScriptRunner]
    EngineLib[GameEngine + RealTimeArbiter + Controller]
    Main --> EngineLib
  end
  subgraph server [KungFuChessServer.exe]
    SM[server_main.cpp]
    Session[GameSession]
    SM --> Session --> EngineLib
  end
  subgraph client [KungFuChessGraphics.exe - online only]
    GfxMain[graphics_main.cpp - runOnline only]
    RemotePath[RemoteStateSource / RemoteBoardInput]
    GfxMain --> RemotePath
    RemotePath --> RulesLib[librules]
  end
  subgraph shared [Single source, linked where needed]
    RulesLib
    Protocol[protocol/ DTOs + wire]
    ModelLib[libmodel]
    RulesLib --> ModelLib
    Protocol --> ModelLib
  end
  EngineLib --> RulesLib
```

---

## Part A — Exact file list: what causes GameEngine in the client today

### A1. Direct `.cpp` objects in graphics build (must remove from client target)

From [`build.bat`](build.bat) lines 238–240 (`GRAPHICS_ENGINE_SOURCES`) and matching [`CMakeLists.txt`](CMakeLists.txt) lines 246–277:

| File | Why it pulls engine state |
|------|---------------------------|
| [`src/engine/GameEngine.cpp`](src/engine/GameEngine.cpp) | Defines `GameEngine` (turns, timing, scoring, arbiter) |
| [`src/realtime/RealTimeArbiter.cpp`](src/realtime/RealTimeArbiter.cpp) | Motion/rest timing authority |
| [`src/input/Controller.cpp`](src/input/Controller.cpp) | Offline input → `GameEngine&` |
| [`src/graphics/LocalEngineStateSource.cpp`](src/graphics/LocalEngineStateSource.cpp) | Offline frame source wrapping `GameEngine` |
| [`src/graphics/IBoardInput.cpp`](src/graphics/IBoardInput.cpp) | Contains `LocalBoardInput` methods using `Controller` + `GameEngine` |
| [`src/graphics/IFrameSideEffects.cpp`](src/graphics/IFrameSideEffects.cpp) | Contains `LocalFrameSideEffects` using `GameEngine` + arrival/score publish |

Also bundled but **not** GameEngine-specific (keep or trim per target):
- `src/model/{Cell,Board,Piece,Position}.cpp` — client needs subset for `Board` + `RuleEngine` UX
- `src/model/GameState.cpp` — **server/console/engine only** (implements `GameState` class)
- `include/model/GameState.h` — **delete**; replaced by split below
- `src/rules/{PieceRules,RuleEngine}.cpp` — **keep on client** via static lib
- `src/input/BoardMapper.cpp` — keep (used by `GraphicsApplication`)
- `src/bus/{EventBus,GameEvent,SoundSubscriber,MoveHistorySubscriber}.cpp` — keep
- `src/protocol/{Algebraic,CommandParser,StateDeserializer}.cpp` — keep (no `StateSerializer` on client today)

### A2. Direct `#include "engine/GameEngine.h"` (compile-time coupling)

| File | Issue |
|------|-------|
| [`src/graphics_main.cpp`](src/graphics_main.cpp) | Includes `GameEngine.h`, defines `runOffline()` |
| [`include/graphics/IBoardInput.h`](include/graphics/IBoardInput.h) | Includes `GameEngine.h` + `Controller.h` for **all** consumers of `IBoardInput` |
| [`include/graphics/IFrameSideEffects.h`](include/graphics/IFrameSideEffects.h) | Includes `GameEngine.h` + `RealTimeArbiter.h` for **all** consumers |
| [`include/graphics/LocalEngineStateSource.h`](include/graphics/LocalEngineStateSource.h) | Entire header is offline-only — **delete** (per your choice) |
| [`include/input/Controller.h`](include/input/Controller.h) | Console/server only after split |

**Not client problems** (server/console/protocol-server only):
- [`include/server/GameSession.h`](include/server/GameSession.h)
- [`include/protocol/StateSerializer.h`](include/protocol/StateSerializer.h)
- [`src/texttests/ScriptRunner.cpp`](src/texttests/ScriptRunner.cpp)

### A3. Transitive include chain affecting online client (even if `.cpp` removed)

Even with `runOffline` deleted, **today** any TU that includes [`include/GraphicsApplication.h`](include/GraphicsApplication.h) transitively gets `GameEngine.h` because:

```
GraphicsApplication.h
  → graphics/IBoardInput.h        → engine/GameEngine.h
  → graphics/IFrameSideEffects.h  → engine/GameEngine.h
```

[`include/GraphicsApplication.h`](include/GraphicsApplication.h) itself is clean (uses only interfaces + DTO headers). The pollution is in the two graphics adapter headers above.

### A4. Online path files that legitimately stay on client (no GameEngine)

These already avoid `GameEngine` at source level:

- [`src/GraphicsApplication.cpp`](src/GraphicsApplication.cpp)
- [`src/client/RemoteStateSource.cpp`](src/client/RemoteStateSource.cpp)
- [`src/client/RemoteBoardInput.cpp`](src/client/RemoteBoardInput.cpp) — uses `RuleEngine` + `Board` built from snapshot (UX only)
- All other `src/client/*` except none use GameEngine
- [`include/client/RemoteBoardInput.h`](include/client/RemoteBoardInput.h) — explicitly documents no local `GameEngine`

### A5. GameSnapshot / GameState header split (compile-time client guarantee)

**Problem:** `include/model/GameState.h` today exposes both the wire DTO (`GameSnapshot`) and the engine aggregate (`GameState` class). With blanket `-Iinclude`, the client could always `#include "model/GameState.h"`.

**Split:**

| File | Location | Contents | Who may include |
|------|----------|----------|-----------------|
| `GameSnapshot.h` | `include/model/GameSnapshot.h` | `GameSnapshot` struct only | client, server, protocol, graphics |
| `GameState.h` | `include/engine/GameState.h` | `GameState` class; `#include "model/GameSnapshot.h"` | server, console, engine tests only |

**Delete:** `include/model/GameState.h`

**Update includes (client-side → `model/GameSnapshot.h`):**

- [`include/graphics/IFrameStateSource.h`](include/graphics/IFrameStateSource.h)
- [`include/graphics/IFrameSideEffects.h`](include/graphics/IFrameSideEffects.h)
- [`include/client/RemoteStateSource.h`](include/client/RemoteStateSource.h)
- [`include/protocol/StateDeserializer.h`](include/protocol/StateDeserializer.h)

**Update includes (engine/server-side → `engine/GameState.h`):**

- [`include/engine/GameEngine.h`](include/engine/GameEngine.h)
- [`src/model/GameState.cpp`](src/model/GameState.cpp)

**Compile-time guarantee for graphics client:**

1. Move [`include/GraphicsApplication.h`](include/GraphicsApplication.h) → `include/graphics/GraphicsApplication.h` (avoids blanket `-Iinclude` root).
2. Graphics client build uses **narrow include paths** (no `include/engine`, no `include/server`, no `include/auth`):
   ```
   include/model, include/client, include/view, include/graphics,
   include/bus, include/protocol, include/input, include/util,
   include/rules, include/realtime
   ```
3. `#include "model/GameState.h"` → **file not found** (deleted).
4. `#include "engine/GameState.h"` → **file not found** (engine dir not on include path).
5. Optional CI guard: grep client TUs for `GameState.h` / `engine/GameEngine.h` → must be zero matches.

---

## Part B — Proposed target structure

### B1. Four executables (rename/clarify, no folder move yet)

| Target | Entry | Toolchain | Role |
|--------|-------|-----------|------|
| **KungFuChess** (`console`) | [`src/main.cpp`](src/main.cpp) | MinGW g++ | Stdin script replay; **only offline/local authoritative play** |
| **KungFuChessServer** (`server`) | [`src/server_main.cpp`](src/server_main.cpp) | MinGW g++ | Authoritative online server |
| **KungFuChessGraphics** (`graphics-client`) | [`src/graphics_main.cpp`](src/graphics_main.cpp) | MSVC cl | Online OpenCV client only |
| **Tests** | existing test mains | mixed | per-target link sets |

`build.bat` mapping (proposed commands unchanged for UX):
- `build.bat` → **console**
- `build.bat server` → **server**
- `build.bat graphics` → **graphics-client** (online only)
- `build.bat test` / `server-test` / `graphics-test` → updated link sets

### B2. Static libraries (single source of truth)

**Keep paths** under existing `include/` + `src/` (no physical folder move in this phase).

| Library | Sources | Linked by |
|---------|---------|-----------|
| **libkfc_model** | `src/model/Cell.cpp`, `Board.cpp`, `Piece.cpp`, `Position.cpp` | rules, engine, client, server, tests |
| **libkfc_gamestate** | `src/model/GameState.cpp` | engine, server, console — **not client** |
| **libkfc_rules** | `src/rules/PieceRules.cpp`, `RuleEngine.cpp` | engine, server, **client**, tests |
| **libkfc_realtime** | `src/realtime/RealTimeArbiter.cpp` | engine, server, console only |
| **libkfc_engine** | `src/engine/GameEngine.cpp` | server, console, engine tests |
| **libkfc_protocol_common** | `src/protocol/Algebraic.cpp`, `CommandParser.cpp` | server, client, tests |
| **libkfc_protocol_server** | `src/protocol/StateSerializer.cpp` | server, server-test only |
| **libkfc_protocol_client** | `src/protocol/StateDeserializer.cpp` | client, client/server integration tests |

**Note on dual toolchains:** MinGW-built `.a` cannot link into MSVC graphics. “Single source” = **one `.cpp` path in repo**, compiled separately per toolchain (CMake handles this automatically; `build.bat` lists the same source paths in both g++ and cl blocks).

### B3. Exact `.cpp` membership per executable

#### KungFuChessGraphics (online client) — **must NOT contain**

- `src/engine/GameEngine.cpp`
- `src/realtime/RealTimeArbiter.cpp`
- `src/input/Controller.cpp`
- `src/graphics/LocalEngineStateSource.cpp` (**delete file**)
- Local implementations removed from `IBoardInput.cpp` / `IFrameSideEffects.cpp`
- `src/model/GameState.cpp` and `include/engine/GameState.h` (not on client include path)

#### KungFuChessGraphics — **must contain**

```
src/graphics_main.cpp          (runOnline only; strip --offline)
src/GraphicsApplication.cpp      (includes graphics/GraphicsApplication.h after move)
src/view/{Img,Renderer}.cpp
src/graphics/{Animation,AnimationLoader,AnimationCache,PieceVisual,
  GraphicsConfigLoader,AssetPaths,BoardLayout,FileFrameSource,
  FileBoardSource,FileConfigSource,BoardLayoutLoader}.cpp
src/graphics/IBoardInput.cpp     (NoOpBoardInput only after split)
src/graphics/IFrameSideEffects.cpp (NoOpFrameSideEffects only after split)
src/input/BoardMapper.cpp
src/client/{InboundMessageQueue,WebSocketClient,SessionBootstrap,
  RemoteStateSource,RemoteBoardInput,IMatchmaker,RoomDialog,
  InternalErrorDialog,ResignConfirmDialog}.cpp
src/bus/{EventBus,GameEvent,SoundSubscriber,MoveHistorySubscriber}.cpp
src/util/{Logger,Env}.cpp
+ link libkfc_rules → libkfc_model
+ link libkfc_protocol_common + libkfc_protocol_client
```

#### KungFuChess (console)

```
src/main.cpp
src/texttests/{ScriptParser,ScriptRunner}.cpp
src/io/{BoardParser,BoardPrinter}.cpp
src/input/{BoardMapper,Controller}.cpp
+ link libkfc_engine → libkfc_realtime → libkfc_rules → libkfc_model + libkfc_gamestate
```

#### KungFuChessServer

Current server source list unchanged in essence; replace inline model/rules/engine `.cpp` duplication with static lib links.

---

## Part C — Code changes required (implementation phase)

### C0. GameSnapshot / GameState header split

1. Create [`include/model/GameSnapshot.h`](include/model/GameSnapshot.h) with `GameSnapshot` struct.
2. Create [`include/engine/GameState.h`](include/engine/GameState.h) with `GameState` class (`#include "model/GameSnapshot.h"`).
3. Delete [`include/model/GameState.h`](include/model/GameState.h).
4. Update all `#include "model/GameState.h"` in client/protocol/graphics headers → `"model/GameSnapshot.h"`.
5. Update engine/server TUs → `#include "engine/GameState.h"`.
6. Move [`include/GraphicsApplication.h`](include/GraphicsApplication.h) → [`include/graphics/GraphicsApplication.h`](include/graphics/GraphicsApplication.h); update `#include` in [`src/GraphicsApplication.cpp`](src/GraphicsApplication.cpp) and [`src/graphics_main.cpp`](src/graphics_main.cpp).
7. Graphics client build: narrow include paths (see A5) — no `include/engine` on path.

### C1. Delete offline graphics path (your choice: delete)

Remove entirely:
- `runOffline()`, `--offline` parsing, help text in [`src/graphics_main.cpp`](src/graphics_main.cpp)
- [`include/graphics/LocalEngineStateSource.h`](include/graphics/LocalEngineStateSource.h) + [`src/graphics/LocalEngineStateSource.cpp`](src/graphics/LocalEngineStateSource.cpp)
- `LocalBoardInput` class from [`include/graphics/IBoardInput.h`](include/graphics/IBoardInput.h) + implementation in [`src/graphics/IBoardInput.cpp`](src/graphics/IBoardInput.cpp)
- `LocalFrameSideEffects` from [`include/graphics/IFrameSideEffects.h`](include/graphics/IFrameSideEffects.h) + implementation in [`src/graphics/IFrameSideEffects.cpp`](src/graphics/IFrameSideEffects.cpp)

After cleanup, headers contain **only** abstract interfaces + `NoOp*` stubs used by online client.

### C2. Purify interface headers (critical for compile-time guarantee)

[`include/graphics/IBoardInput.h`](include/graphics/IBoardInput.h):
- Remove `#include "engine/GameEngine.h"` and `#include "input/Controller.h"`
- Keep: `IBoardInput`, `NoOpBoardInput` declarations

[`include/graphics/IFrameSideEffects.h`](include/graphics/IFrameSideEffects.h):
- Remove `#include "engine/GameEngine.h"` and `#include "realtime/RealTimeArbiter.h"`
- Use `#include "model/GameSnapshot.h"` instead of `GameState.h`
- Keep: `IFrameSideEffects`, `NoOpFrameSideEffects`

[`src/graphics_main.cpp`](src/graphics_main.cpp):
- Remove all engine/controller/local-graphics includes
- Single path: `runOnline()` only

### C3. CMake refactor ([`CMakeLists.txt`](CMakeLists.txt))

1. Add `add_library(kfc_model ...)`, `kfc_rules`, `kfc_realtime`, `kfc_engine`, protocol libs.
2. `target_link_libraries(KungFuChessGraphics PRIVATE kfc_rules kfc_protocol_common kfc_protocol_client ...)` — **no** `kfc_engine`, **no** `kfc_gamestate`.
3. `target_include_directories(KungFuChessGraphics PRIVATE ...)` — narrow paths (A5); exclude `include/engine`, `include/server`, `include/auth`.
4. Replace `${GRAPHICS_ENGINE_SOURCES}` with `${GRAPHICS_CLIENT_SOURCES}` (slim list above).
5. Same slim list for `KungFuChessGraphicsTests` (tests do not need GameEngine — verified: no Graphics* test references engine).

### C4. build.bat refactor ([`build.bat`](build.bat))

1. Introduce reusable variables mirroring CMake libs:
   - `MODEL_SOURCES`, `RULES_SOURCES`, `ENGINE_SOURCES_CORE`, `PROTOCOL_COMMON`, etc.
2. **MinGW targets** (`console`, `server`, `test`, `server-test`): optionally compile+archive `build\libkfc_rules.a` once, link into multiple exes.
3. **MSVC graphics block**: compile same `RULES_SOURCES` + slim client list with `cl`; do **not** reference `GameEngine.cpp`.
4. Graphics `GRAPHICS_INCLUDES`: narrow paths per A5 (not blanket `-Iinclude`).
5. Add post-build verification step (see Part E).

---

## Part D — RuleEngine “shared without duplication”

**What “single source of truth” means here:**

- One pair of files: [`src/rules/PieceRules.cpp`](src/rules/PieceRules.cpp), [`src/rules/RuleEngine.cpp`](src/rules/RuleEngine.cpp)
- CMake `add_library(kfc_rules STATIC ...)` linked by both `KungFuChessServer` and `KungFuChessGraphics`
- Object files are compiled **once per toolchain** (MinGW vs MSVC) — not duplicate source, not forked logic

**Dependency chain preserved:**

```
RuleEngine → Board, Piece (libkfc_model)
GameEngine → RuleEngine + RealTimeArbiter (server/console only)
RemoteBoardInput → RuleEngine (client UX for legal-move overlays)
```

**Client model subset:** link `libkfc_model` without `libkfc_gamestate` — sufficient for `Board(snap.cells)` in [`RemoteBoardInput::legalMovesFromSelection`](src/client/RemoteBoardInput.cpp). Client headers use `model/GameSnapshot.h` only; `engine/GameState.h` is not on the client include path.

---

## Part E — Verification (must pass before merge)

1. **Link symbol audit** on `build\KungFuChessGraphics.exe`:
   - `dumpbin /SYMBOLS` (MSVC) or `nm` — **zero** `GameEngine`, `RealTimeArbiter`, `Controller`, `LocalEngineStateSource` symbols
2. **Build matrix:**
   - `.\build.bat` (console)
   - `.\build.bat test`
   - `.\build.bat server`
   - `.\build.bat server-test`
   - `.\build.bat graphics`
   - `.\build.bat graphics-test`
3. **Runtime smoke:**
   - Console: pipe sample input file
   - Server + graphics client: AUTH → PLAY or CREATE_ROOM → seated moves
   - Confirm `--offline` flag removed / rejected with clear message
4. **Include guards:**
   - Client TUs must not match `#include "engine/GameEngine.h"` or `#include "model/GameState.h"` or `#include "engine/GameState.h"`
   - Attempting `#include "model/GameState.h"` in a client TU must fail compile (file deleted)

---

## Part F — Risks and breakage

| Risk | Impact | Mitigation |
|------|--------|------------|
| Header pollution in `IBoardInput.h` / `IFrameSideEffects.h` | Client still compiles against GameEngine even after `.cpp` removal | C2 header purge before relinking |
| Dual toolchain (MinGW server vs MSVC graphics) | Cannot share one `.a` across exes | Same source paths in both blocks; document in README |
| Deleting Local* breaks docs/plans referencing `--offline` | Confusing docs | Update [`AGENTS.md`](AGENTS.md), [`.cursor/rules/agents.mdc`](.cursor/rules/agents.mdc), [`README.md`](README.md) |
| `InternalErrorDeserializeTest` includes `StateSerializer.h` | Still valid in **server-test** (not graphics client) | Keep test in server-test target only |
| `KungFuChessEngineTests` includes server `.cpp` files (`MatchQueue`, etc.) | Unrelated to this split but pre-existing coupling | No change required unless tests fail |
| `GameState.h` exposed `GameSnapshot` + `GameState` together | Client could include engine aggregate | **Resolved:** split to `model/GameSnapshot.h` + `engine/GameState.h`; narrow client include paths |
| Moving `GraphicsApplication.h` | Breaks existing `#include "GraphicsApplication.h"` | Update 2 TUs + any docs referencing old path |
| Users/scripts using `KungFuChessGraphics --offline` | Break | Document migration: use `KungFuChess.exe` stdin mode |

**Tests crossing boundaries (remain as-is):**
- [`tests/ResignLeaveClientTest.cpp`](tests/ResignLeaveClientTest.cpp) — client types in server-test: OK
- [`tests/InternalErrorDeserializeTest.cpp`](tests/InternalErrorDeserializeTest.cpp) — serializer + deserializer: OK for server-test
- Engine tests (`GameEngineTest`, `ControllerTest`, `RealTimeArbiterTest`) — console/engine suite only

---

## Part G — Time estimate per step

| Step | Work | Estimate |
|------|------|----------|
| 0. GameSnapshot / GameState split + move GraphicsApplication.h | 10 files touched, 2 created, 1 deleted | 45–60 min |
| 1. Purify headers + delete Local* / runOffline | 6 files touched, delete 2 files | 30–45 min |
| 2. Slim `graphics_main.cpp` to online-only | 1 file | 15 min |
| 3. CMake static libs + retarget executables | [`CMakeLists.txt`](CMakeLists.txt) | 60–90 min |
| 4. build.bat variables + graphics/server/console lists | [`build.bat`](build.bat) | 60–90 min |
| 5. Fix graphics-test link set | build scripts | 20 min |
| 6. Full build matrix + symbol audit | terminal | 30–45 min |
| 7. Doc updates (AGENTS, README, agents.mdc) | 3 files | 30 min |
| **Total** | | **~4–5 hours** |

---

## Part H — Explicit non-goals (this phase)

- No physical `client/` / `server/` / `shared/` directory move
- No removal of `RuleEngine` from client (UX legal-move overlays stay)
- No protocol schema/codegen change
- No server-driven `legal_moves` in wire JSON (future enhancement)
- No git commits unless you request after implementation

---

## Implementation order (recommended)

0. GameSnapshot / GameState split + move `GraphicsApplication.h` (compile-time client guarantee)
1. Header purge + delete offline Local* code (prevents transitive GameEngine includes)
2. Slim graphics_main + build lists (remove engine `.cpp` from graphics target)
3. Introduce CMake static libs and wire targets
4. Mirror lib structure in build.bat (narrow graphics include paths)
5. Verification + doc updates
