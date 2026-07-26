---
name: Rooms Create Join
overview: Architecture for private Rooms (CREATE_ROOM / JOIN_ROOM / LEAVE_ROOM) that bypass MatchCoordinator, use a RoomManager waiting-room map keyed by shareable code, promote to existing createMatch on join, and open a native Win32 dialog from the graphics lobby for code entry.
todos:
  - id: server-waiting-room
    content: RoomManager waitingByCode_ + createWaitingRoom/joinWaitingRoom/cancelWaitingRoom (FSM checks inside); promote via createMatch; code maps for live matches
    status: completed
  - id: registry-fsm
    content: Add ClientState::WaitingInRoom + set/clear helpers; WebSocketServer thin dispatch for CREATE_ROOM/JOIN_ROOM/LEAVE_ROOM and onClose cancel
    status: completed
  - id: wire-protocol
    content: room_waiting + room_left JSON + error reasons; RemoteMessageKind; do not touch WireCommandKind
    status: completed
  - id: client-phase-ui
    content: MatchPhase::WaitingInRoom + roomCode_; IMatchmaker create/join/leave; UiChrome ROOM button; Win32 RoomDialog; Leave control while waiting
    status: completed
  - id: tests-docs-build
    content: Unit tests for waiting/join/leave/collision/creator disconnect; update AGENTS/architecture; register new cpp in build
    status: completed
isProject: false
---

# Rooms (Create/Join) — Architecture Design

## Goals and non-goals

**In scope:** private rooms via typed code; half-open waiting; wire + client phase + lobby GUI dialog; creator = White / joiner = Black; immediate teardown if creator leaves while waiting (disconnect **or** explicit `LEAVE_ROOM`).

**Out of scope:** Viewer/spectator join (stays TODO), room listing, ELO/queue integration, self-play, changes under `model/` / `rules/` / `realtime/` / `engine/`.

---

## End-to-end flow

```mermaid
sequenceDiagram
  participant UI as GraphicsApp
  participant Dlg as Win32RoomDialog
  participant WS as WebSocketServer
  participant RM as RoomManager
  participant Reg as ConnectionRegistry

  UI->>Dlg: Room button click
  Dlg-->>UI: Create code_or_empty / Join code / Cancel
  alt Create
    UI->>WS: CREATE_ROOM [code]
    WS->>RM: createWaitingRoom
    RM->>Reg: setWaitingInRoom
    WS-->>UI: room_waiting code
  else Join
    UI->>WS: JOIN_ROOM code
    WS->>RM: joinWaitingRoom
    RM->>RM: createMatch white black
    RM->>Reg: setSeated W and B
    WS-->>UI: welcome plus state both seats
  else Leave waiting
    UI->>WS: LEAVE_ROOM
    WS->>RM: cancelWaitingRoom
    RM->>Reg: setAuthenticatedFromWaiting
    WS-->>UI: room_left
  end
```

Matchmaking `PLAY` path is unchanged: still `MatchCoordinator::play` → `createMatch` ([`WebSocketServer.cpp` 165–180](src/server/WebSocketServer.cpp)). Rooms never call `MatchCoordinator`.

---

## 1. RoomManager half-open design

### Why not half-open `MatchRoom`

[`MatchRoom` constructs `GameSession` + rating/sound/move-log subscriptions in the ctor](src/server/MatchRoom.cpp) (lines 11–21). [`seatPlayers`](src/server/MatchRoom.cpp) (45–58) always fills both seats and marks both connected. Soft-disconnect / rebind ([`MatchRoom.h` 88–91](include/server/MatchRoom.h)) assume a two-seat live match. Starting a session with one player would tick an empty game and entangle waiting with reconnect grace (decision #7 forbids that).

**Chosen shape:** waiting state lives on `RoomManager` as a separate map; live games still go through existing [`createMatch`](src/server/RoomManager.cpp) (45–77).

### New types / members on `RoomManager`

```text
struct WaitingRoom {
  std::string code;          // normalized lookup key
  ConnectionHdl white;
  std::string whiteUsername;
};

// existing:
map<int, unique_ptr<MatchRoom>> rooms_;
int nextMatchId_ = 1;

// new:
unordered_map<string, WaitingRoom> waitingByCode_;
unordered_map<string, int> liveCodeToMatchId_;  // code retained after promote (spectator-ready)
unordered_map<int, string> matchIdToCode_;      // reverse for tearDown cleanup
```

**Code is the external lookup key.** Internal `matchId` stays sequential and is allocated only when the match goes live inside `createMatch` (same [`nextMatchId_++`](src/server/RoomManager.cpp) at line 54). Waiting rooms do not consume a `matchId`. This keeps matchmaking IDs and room codes independent, and leaves a stable `code → matchId` map for future viewers without changing `WireCommandKind` or engine types.

### Validation ownership (locked)

FSM checks live **inside** `RoomManager` entry points — same precedent as [`MatchCoordinator::play`](src/server/MatchCoordinator.cpp) (10–32), **not** “caller ensures”. `WebSocketServer` only parses the line, calls the method, and sends `errorReason` or `messages`.

Shared reject matrix for `createWaitingRoom` / `joinWaitingRoom` (evaluated before domain work):

| Client state | `errorReason` | Returned by |
|--------------|---------------|-------------|
| missing client / not `Authenticated` | `not_authenticated` | `createWaitingRoom`, `joinWaitingRoom` |
| `Viewer` | `viewer_cannot_play` | `createWaitingRoom`, `joinWaitingRoom` |
| `Queued` | `already_searching` | `createWaitingRoom`, `joinWaitingRoom` |
| `WaitingInRoom` | `already_in_room` | `createWaitingRoom`, `joinWaitingRoom` |

`cancelWaitingRoom` has its own gate (see below).

### New `RoomManager` methods

| Method | Behavior |
|--------|----------|
| `createWaitingRoom(hdl, optionalCode) → RoomCommandResult` | Apply shared reject matrix above; then normalize/validate or generate code; if code in `waitingByCode_` or `liveCodeToMatchId_` → `room_code_taken`; illegal/empty supplied code → `invalid_room_code`; generate failure after retries → `room_code_generate_failed`; on success: insert `WaitingRoom`, `registry_.setWaitingInRoom(hdl)`, outbound `room_waiting` to creator only |
| `joinWaitingRoom(hdl, code) → RoomCommandResult` | Apply shared reject matrix above; illegal/empty code → `invalid_room_code`; code missing from `waitingByCode_` → if in `liveCodeToMatchId_` then `room_full` else `room_not_found`; on success: erase waiting entry, `createMatch(white, joiner)`, record code in `liveCodeToMatchId_` / `matchIdToCode_`, return welcome+state from `createMatch` |
| `cancelWaitingRoom(hdl) → RoomCommandResult` | **Valid only from `WaitingInRoom`** (and hdl must be the waiting creator). Else → `not_seated`. On success: erase waiting + code from waiting maps, `registry_.setAuthenticatedFromWaiting(hdl)`, outbound **`room_left`** to that client. Used from `LEAVE_ROOM` **and** from `onClose` (onClose may ignore outbound / skip send after teardown — same cleanup body) |
| `isWaitingCreator(hdl) const` | Optional helper for `onClose` / tests |

**Do not** invent a State-pattern hierarchy. Parallel to how queue vs seated is split today (`MatchCoordinator` vs `RoomManager`).

### Registry FSM addition

Add `ClientState::WaitingInRoom` next to `Queued` ([`ConnectionRegistry.h` 26–31](include/server/ConnectionRegistry.h)):

- `setWaitingInRoom(hdl)` — called only from `createWaitingRoom` after checks pass (mirror [`setQueued`](src/server/ConnectionRegistry.cpp) 99–104)
- `setAuthenticatedFromWaiting(hdl)` — called from `cancelWaitingRoom` (mirror [`setAuthenticatedFromQueue`](src/server/ConnectionRegistry.cpp) 106–112)
- `ClientConn` may store `std::string roomCode` for debug/logs (optional; server maps are source of truth)

### Dispatch rules in [`WebSocketServer::onMessage`](src/server/WebSocketServer.cpp) (163–184)

Thin dispatcher only — **no duplicate Authenticated/Viewer/Queued matrix for room cmds** (RoomManager owns that). Route by line + coarse state:

| Client state | Line | Action |
|--------------|------|--------|
| `Authenticated` / `Queued` / `WaitingInRoom` | `CREATE_ROOM`… | `createWaitingRoom` → send error or messages |
| `Authenticated` / `Queued` / `WaitingInRoom` | `JOIN_ROOM`… | `joinWaitingRoom` → send error or messages |
| `WaitingInRoom` | `LEAVE_ROOM` | `cancelWaitingRoom` → send error or `room_left` |
| not `WaitingInRoom` | `LEAVE_ROOM` | still call `cancelWaitingRoom` (returns `not_seated`) **or** short-circuit `not_seated` — either way reason is `not_seated` |
| `WaitingInRoom` | `PLAY` | **do not** call `MatchCoordinator` (it would mis-label as `not_authenticated`); send `already_in_room` |
| `Authenticated` / `Queued` | `PLAY` | existing `matchCoordinator_.play` path |
| `Viewer` | room / play lines | existing early Viewer branch may remain as defense in depth; RoomManager still returns `viewer_cannot_play` if ever called |

Seated path unchanged (`handleSeatedCommand`).

### `onClose` ([`WebSocketServer.cpp` 57–85](src/server/WebSocketServer.cpp))

Before / beside existing queue remove + soft-disconnect:

- If `WaitingInRoom` → `roomManager_.cancelWaitingRoom(hdl)` — **immediate**, no 20s grace, no `opponent_disconnected`. No need to send `room_left` on a closing socket.
- Seated path unchanged

Matchmaking `createMatch` leaves `matchIdToCode_` empty (no code). Tear-down erases code maps only when present.

### Spectator-future note (must not block)

- Keep `liveCodeToMatchId_` for the life of the match; tear down releases the code.
- Today `JOIN_ROOM` on a live code returns `room_full` from `joinWaitingRoom`. Later that branch becomes Viewer seating + broadcast (existing TODO at [`RoomManager.cpp` 33](src/server/RoomManager.cpp) / [`WebSocketServer.cpp` 118–120](src/server/WebSocketServer.cpp)).
- Do **not** put waiting creators in `Seated` or start `GameSession` early — that would force soft-disconnect semantics onto abandoned creates and complicate “3rd+ join = viewer”.

---

## 2. Wire protocol

Still pre-seat plain text beside `AUTH` / `PLAY` — **not** in [`WireCommandKind`](include/protocol/CommandParser.h) (11–16).

### Client → server

| Line | Meaning |
|------|---------|
| `CREATE_ROOM` | Server generates code |
| `CREATE_ROOM <code>` | Client-chosen code |
| `JOIN_ROOM <code>` | Join waiting room by code |
| `LEAVE_ROOM` | Abandon waiting room; return to Authenticated / Lobby without closing the socket |

Parsing: same style as `line == "PLAY"` / `AUTH` prefix in [`WebSocketServer::onMessage`](src/server/WebSocketServer.cpp) / [`AuthController`](src/auth/AuthController.cpp). Recommend a tiny `protocol::parseRoomCommand(line)` helper (optional) returning kind + code string — still not `WireCommandKind`.

### Server → client (JSON `type`)

| type | When | Payload | Produced via |
|------|------|---------|--------------|
| `room_waiting` | CREATE succeeded | `{ "type":"room_waiting", "code":"<normalized>" }` | `createWaitingRoom` messages |
| `room_left` | LEAVE succeeded (explicit path) | `{ "type":"room_left" }` | `cancelWaitingRoom` messages |
| `welcome` + `state` | JOIN succeeded (both seats) | Unchanged serializers ([`StateSerializer`](include/protocol/StateSerializer.h) 17–19, existing `createMatch`) | `joinWaitingRoom` → `createMatch` |
| `error` | Failures | `{ "type":"error", "reason":"..." }` | any method’s `errorReason` |

Extend [`RemoteMessageKind`](include/protocol/StateDeserializer.h) (15–26) with `RoomWaiting` and `RoomLeft`; add `serializeRoomWaitingJson(code)` and `serializeRoomLeftJson()`.

### Leave ack decision (locked)

**Server sends `room_left` on successful `LEAVE_ROOM`.** Phase return to Lobby is **server-driven** (mirror `room_waiting` → `WaitingInRoom`), not silent optimism.

- Dialog **Cancel before send** stays local silence (no wire) — unchanged.
- Optimistic client Lobby-on-send is **not** used for leave: if leave fails (`not_seated`), client must stay in `WaitingInRoom` until a real `room_left` arrives.
- `onClose` while waiting: no `room_left` required (socket is gone).

### `error.reason` values (who returns them)

| reason | When | Returned by |
|--------|------|-------------|
| `not_authenticated` | missing client / not Authenticated | `createWaitingRoom`, `joinWaitingRoom` |
| `viewer_cannot_play` | Viewer CREATE/JOIN | `createWaitingRoom`, `joinWaitingRoom` |
| `already_searching` | Queued CREATE/JOIN | `createWaitingRoom`, `joinWaitingRoom` |
| `already_in_room` | WaitingInRoom CREATE/JOIN; also WS reject of `PLAY` while WaitingInRoom | `createWaitingRoom`, `joinWaitingRoom`; WS for `PLAY` |
| `room_code_taken` | CREATE code collides (waiting or live) | `createWaitingRoom` |
| `invalid_room_code` | bad/empty supplied code on CREATE or JOIN | `createWaitingRoom`, `joinWaitingRoom` |
| `room_code_generate_failed` | server generate exhausted retries | `createWaitingRoom` |
| `room_not_found` | JOIN unknown / abandoned code | `joinWaitingRoom` |
| `room_full` | JOIN code belongs to an already-live match (viewer path later) | `joinWaitingRoom` |
| `not_seated` | `LEAVE_ROOM` when not `WaitingInRoom` | `cancelWaitingRoom` |

No new success type for joiner beyond existing `welcome`.

---

## 3. Client phase + surfacing

### `MatchPhase`

Add `WaitingInRoom` to [`MatchPhase`](include/client/RemoteStateSource.h) (21–27) — distinct from `Searching`.

New field on `RemoteStateSource`: `std::string roomCode_`.

| Event | Phase | Status / banner |
|-------|-------|-----------------|
| `room_waiting` | `WaitingInRoom` | status e.g. `Room code: AB12XY — waiting for opponent`; banner may repeat code; Play/Room lobby buttons hidden; show Leave affordance |
| `room_left` | `Lobby` | clear `roomCode_`; restore lobby status (`Connected as … Click Play.`); Play/Room visible again |
| `welcome` | `Seated` (existing) | clear `roomCode_`; existing seated status |
| creator transport `disconnected` while waiting | `Disconnected` / reconnect policy: **do not** auto-resume a waiting room (room already torn down server-side); back to lobby Play/Room |
| `error` from failed CREATE/JOIN | stay `Lobby` | status shows reason |
| `error` `not_seated` on LEAVE | stay `WaitingInRoom` | status shows reason (should be rare) |
| `error` `already_in_room` on PLAY while waiting | stay `WaitingInRoom` | status shows reason |

`isPlayVisible()` / `isRoomEntryVisible()` ([`RemoteStateSource.cpp` 90–92](src/client/RemoteStateSource.cpp)): Lobby/Disconnected only — **not** WaitingInRoom.

While `WaitingInRoom`, UI exposes **Leave** (button or dialog action) → `LEAVE_ROOM` wire; transition to Lobby only on `room_left`.

### `IMatchmaker` / UI hooks

Extend [`IMatchmaker`](include/client/IMatchmaker.h) (minimal, same DI as Play):

- `bool isRoomEntryVisible() const` — same visibility as Play for online lobby
- `void requestCreateRoom(const std::string& codeOrEmpty)`
- `void requestJoinRoom(const std::string& code)`
- `void requestLeaveRoom()` — sends `LEAVE_ROOM`; no local phase change until `room_left`
- `bool isLeaveRoomVisible() const` — true when remote phase is `WaitingInRoom`

`WsMatchmaker` sends `CREATE_ROOM` / `CREATE_ROOM <code>` / `JOIN_ROOM <code>` / `LEAVE_ROOM`. CREATE/JOIN phase changes are **server-driven** via `room_waiting` / `welcome` (prefer wait for `room_waiting` so displayed code matches server when generated).

[`GraphicsApplication`](src/GraphicsApplication.cpp) (220–254): second lobby button (e.g. ROOM) next to PLAY via extended [`UiChrome`](include/view/Renderer.h) (50–57); click → native dialog → matchmaker create/join. While waiting: Leave control → `requestLeaveRoom()`. Status line shows the code (no OpenCV text field).

---

## 4. Room code generation + collision

**Normalization:** trim; store/lookup as uppercase ASCII.

**Validation (CREATE supplied / JOIN):** length 3–16; charset `[A-Z0-9_]` after normalize; else `invalid_room_code` from the RoomManager method handling the command.

**Generation (CREATE with no code):** 6 chars from `A-Z0-9`; reject collision against `waitingByCode_` ∪ `liveCodeToMatchId_`; retry (~16 attempts) then `room_code_generate_failed` from `createWaitingRoom`.

**Collision on user code:** hard fail `room_code_taken` — no overwrite, no suffix (decision #3).

**Release:** erase code from waiting maps on `cancelWaitingRoom` (LEAVE or creator disconnect); erase from live maps in `tearDownMatch` / double-disconnect / game-over cleanup paths that already remove `rooms_[matchId]`.

---

## 5. Decision #10 — Room UI toolkit (recommendation)

### Evidence of what is linked today

- Graphics link line: `opencv_world451.lib user32.lib gdi32.lib winmm.lib ws2_32.lib wsock32.lib` — [`build.bat` 184](build.bat). Tests similarly link `user32.lib gdi32.lib` ([`build.bat` 126](build.bat)).
- No MFC, Qt, wx, comctl32, or dialog resources in the repo / `third_party`.
- [`Img`](src/view/Img.cpp) exposes mouse callbacks + `cv::waitKey` only (lines 21–31, 263, 277+) — **no text-input widget**. Architecture forbids OpenCV outside `Img`.

### Tradeoff

| Approach | Pros | Cons |
|----------|------|------|
| **Win32 modal (`DialogBoxParam` / code-built dialog via `user32`)** | Matches spec slides; real textbox; already linked; no OpenCV text scaffolding; Cancel is free | Blocks OpenCV frame loop while open; Win32-only (graphics already MSVC/Win32-only per README/`build.bat`) |
| In-loop OpenCV modal | Cross-platform in theory | Large new input stack; fights Img boundary; does not match slides |
| Shell prompt for codes | Tiny | Violates “GUI for Play/Room dialogs”; worse UX |

### Recommendation (locked for implementation)

**Native Win32 modal dialog** in a new client-side unit e.g. [`client/RoomDialog`](include/client/) (or `graphics/`-adjacent but **not** through OpenCV): Create / Join / Cancel + single edit control. `GraphicsApplication` opens it on ROOM button; Cancel = dismiss with no wire traffic. Leave-while-waiting is a separate in-window control (not the dialog Cancel). Link `comctl32` only if needed for modern edit styles; `user32` alone is enough for a basic dialog.

This stays out of `view/Img` and does not expand OpenCV usage.

---

## 6. Files expected to change (implementation step — not now)

- Server: [`RoomManager.h/.cpp`](include/server/RoomManager.h), [`ConnectionRegistry.h/.cpp`](include/server/ConnectionRegistry.h), [`WebSocketServer.cpp`](src/server/WebSocketServer.cpp)
- Protocol: [`StateSerializer`](include/protocol/StateSerializer.h) / [`StateDeserializer`](include/protocol/StateDeserializer.h)
- Client: [`RemoteStateSource`](include/client/RemoteStateSource.h), [`IMatchmaker`](include/client/IMatchmaker.h), new `RoomDialog`, [`GraphicsApplication`](include/GraphicsApplication.h), [`Renderer`/`UiChrome`](include/view/Renderer.h)
- Docs: [`AGENTS.md`](AGENTS.md) / [`.cursor/rules/architecture.mdc`](.cursor/rules/architecture.mdc) when implementing
- Tests: RoomManager waiting/join/leave/collision/creator-disconnect; protocol round-trip; registry WaitingInRoom
- Build: register new `.cpp` in [`build.bat`](build.bat) + [`CMakeLists.txt`](CMakeLists.txt); graphics already has `user32`

**Untouched:** `MatchCoordinator` / `MatchQueue` (except WS must not call `play` while `WaitingInRoom`), `WireCommandKind`, engine/model/rules/realtime, Viewer broadcast TODO body.

---

## Remaining open questions (do not guess)

1. **Code policy tweaks:** Is 3–16 / `[A-Z0-9_]` / case-insensitive acceptable, or does the course spec define an exact format/length?
2. **Lobby chrome:** ROOM button only, or also a Create/Join split that skips a combined dialog? (Architecture assumes one ROOM button → one dialog with Create/Join/Cancel per slides.)
3. **Post-game / tear-down code reuse:** After a coded match ends and code is released, may the same code be CREATE’d again immediately? (Design assumes yes once maps erase.)
4. **`room_full` vs silent ignore for JOIN on live match:** Confirm `room_full` is the v1 reason (recommended) until Viewer work lands.

~~Leave waiting without disconnect~~ — **resolved:** required `LEAVE_ROOM` + `room_left` ack (see §2).
