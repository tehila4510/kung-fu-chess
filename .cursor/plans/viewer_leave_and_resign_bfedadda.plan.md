---
name: Viewer Leave and Resign
overview: Enable `LEAVE_ROOM` for spectators (immediate lobby return, no match impact) and for seated players (client confirmation gate + immediate forfeit via existing `endGame` / `finishEndedMatch` / ELO pipeline). Reuse the existing wire command with state-dependent server behavior — no new command.
todos:
  - id: server-leave-spectator
    content: Add RoomManager::leaveSpectator + WebSocketServer Viewer LEAVE_ROOM intercept (room_left, clearSeat, removeSpectator)
    status: completed
  - id: server-resign-seat
    content: Add RoomManager::resignSeat (endGame player_resigned, per-recipient state reasons, finishEndedMatch) + WebSocketServer Seated intercept
    status: completed
  - id: client-dialog-gating
    content: Add ResignConfirmDialog + RemoteStateSource/WsMatchmaker confirm gating; extend isLeaveRoomVisible for Seated/OpponentDisconnected/spectator
    status: completed
  - id: client-state-handling
    content: Handle you_resigned / opponent_resigned / spectator match_gone in RemoteStateSource → Lobby + distinct status lines
    status: completed
  - id: tests-server
    content: "RoomManagerWaitingTest: viewer leave, resign teardown/ELO, edge cases; update obsolete Viewer not_seated test"
    status: completed
  - id: tests-client
    content: Add ResignLeaveClientTest for visibility flags and state-reason → phase transitions (no Win32)
    status: completed
  - id: build-register
    content: Register new .cpp files in build.bat and CMakeLists.txt
    status: completed
isProject: false
---

# Viewer Leave + Voluntary Player Resign Plan

## Current behavior (baseline)

| ClientState | `LEAVE_ROOM` today | Exit path that works |
|---|---|---|
| `WaitingInRoom` (host) | Success → `room_left` → `Authenticated` | [`cancelWaitingRoom`](src/server/RoomManager.cpp) |
| `Authenticated` / `Queued` | `error: not_seated` | N/A |
| `Seated` | Routed to [`handleSeatedCommand`](src/server/RoomManager.cpp) → `unknown_command` rejected state | **None voluntary** — only socket close → 20s soft-disconnect |
| `Viewer` | Blocked in [`WebSocketServer::onMessage`](src/server/WebSocketServer.cpp) with `viewer_readonly` **before** any leave handler | Socket close → [`removeSpectator`](src/server/RoomManager.cpp) only (connection removed, no `room_left`) |

Client LEAVE button: visible only in `WaitingInRoom` ([`RemoteStateSource::isLeaveRoomVisible`](src/client/RemoteStateSource.cpp)); click → unconditional [`WsMatchmaker::requestLeaveRoom`](src/client/IMatchmaker.cpp) → `LEAVE_ROOM`.

```mermaid
sequenceDiagram
    participant Client
    participant WSS as WebSocketServer
    participant RM as RoomManager
    participant GS as GameSession

    Note over Client,GS: Feature 1 - Viewer LEAVE_ROOM
    Client->>WSS: LEAVE_ROOM
    WSS->>RM: leaveSpectator(hdl)
    RM->>RM: removeSpectator + clearSeat(Viewer→Authenticated)
    RM-->>Client: room_left
    Note over RM: Match continues for seats/spectators

    Note over Client,GS: Feature 2 - Seated LEAVE_ROOM (after client confirm)
    Client->>Client: ResignConfirmDialog
    Client->>WSS: LEAVE_ROOM
    WSS->>RM: resignSeat(hdl)
    RM->>GS: endGame(opponentColor, "player_resigned")
    RM-->>Client: state reason you_resigned
    RM-->>Client: state reason opponent_resigned
    RM->>RM: finishEndedMatch
    RM-->>Client: match_gone (spectators)
```

---

## 1. Wire protocol

### Reuse `LEAVE_ROOM` — no new command

State-dependent dispatch in [`WebSocketServer::onMessage`](src/server/WebSocketServer.cpp):

| Sender state | `LEAVE_ROOM` meaning | Response |
|---|---|---|
| `WaitingInRoom` | Cancel waiting room (unchanged) | `room_left` or `not_seated` |
| `Viewer` | Stop spectating | `room_left` (new) |
| `Seated` | Voluntary resign / forfeit (new) | Per-recipient `state` (see below) |
| `Authenticated` / `Queued` | Invalid | `not_seated` (unchanged) |

**Why reuse is safe:** Each state is mutually exclusive in `ConnectionRegistry`; the command unambiguously means “leave my current room context” — waiting cancel, spectate exit, or match forfeit. A dedicated `RESIGN` command would duplicate routing without reducing ambiguity.

### Response reasons (new string values only)

**Resign path — final `state` JSON `reason` field (top-level, not `GameEnded` event):**

| Recipient | `state.reason` | Notes |
|---|---|---|
| Resigning player | `"you_resigned"` | Confirms deliberate forfeit |
| Opponent (winner) | `"opponent_resigned"` | Distinct from `"opponent_disconnected"` countdown and `"disconnect_timeout"` |
| Spectators | `"player_resigned"` | Neutral; they also receive `match_gone` from teardown |

**`GameEnded` event `reason` (inside `events[]`):** `"player_resigned"` — same semantic family as `"disconnect_timeout"` / `"king_captured"`; consumed by [`RatingSubscriber`](src/bus/RatingSubscriber.cpp) identically (winner color only).

**Viewer leave:** existing `{"type":"room_left"}` — same as waiting-room host leave; client already handles via [`RoomLeft` → `enterLobbyStatus()`](src/client/RemoteStateSource.cpp).

**No new JSON message types** (no `opponent_resigned` top-level type). Per-recipient `state` reasons mirror how clients already branch on `"disconnect_timeout"`.

### Seated `LEAVE_ROOM` today (exact)

1. Passes Viewer gate → `viewer_readonly`
2. Fails `preSeat` block (not Authenticated/Queued/WaitingInRoom) → falls through
3. Enters seated branch → [`handleSeatedCommand`](src/server/RoomManager.cpp) → `session().handleCommand` → `unknown_command` → broadcast rejected `state`

---

## 2. Server logic

### Feature 1 — `RoomManager::leaveSpectator(ConnectionHdl hdl)`

**New public method** in [`include/server/RoomManager.h`](include/server/RoomManager.h) / [`src/server/RoomManager.cpp`](src/server/RoomManager.cpp).

Call path: `WebSocketServer::onMessage` — special-case `LEAVE_ROOM` inside the existing `Viewer` block **before** the readonly rejection:

```cpp
if (line == "LEAVE_ROOM") {
    // leaveSpectator(...)
    return;
}
// existing viewer_readonly for other commands
```

**Logic (reuse disconnect path, keep socket open):**

1. Validate `ClientState::Viewer`, `matchId >= 0`, room exists
2. [`removeSpectator(matchId, hdl)`](src/server/RoomManager.cpp) — same as [`onClose` viewer branch](src/server/WebSocketServer.cpp)
3. [`registry_.clearSeat(hdl)`](src/server/ConnectionRegistry.cpp) — `Viewer` → `Authenticated`, `matchId = -1` (same as [`detachSpectators`](src/server/RoomManager.cpp) single-client path; **do not** call `removeConnection`)
4. Outbound: `serializeRoomLeftJson()` to leaver only
5. **Do not** touch seats, soft-disconnect, `GameSession`, or other spectators

**Difference from `onClose`:** connection stays open; client gets explicit `room_left` ack instead of transport `Disconnected`.

### Feature 2 — `RoomManager::resignSeat(ConnectionHdl hdl)`

**New public method**; invoked from `WebSocketServer` **before** `handleSeatedCommand` when `line == "LEAVE_ROOM"` and `state == Seated`.

**Validation / early errors:**

| Condition | `errorReason` |
|---|---|
| Not `Seated` or bad `matchId` | `not_seated` |
| Room erased / already torn down | `match_gone` |
| Engine already game over | `match_gone` (seat cleared via existing AlreadyOver patterns) |

**Critical: bypass `awaiting_reconnect` freeze for resign only**

[`handleSeatedCommand`](src/server/RoomManager.cpp) rejects all commands when `room.hasSeatAwaitingReconnect()`. **`resignSeat` must NOT use that guard** — the connected player may resign while the opponent is in the 20s reconnect window (deliberate forfeit beats waiting).

Resign applies only to **sender's own seat** (implicit: only connected clients can send).

**Core flow (mirror `disconnect_timeout` tick branch, lines 558–571):**

```cpp
// Pseudocode — actual code in RoomManager::resignSeat
const char winner = opponentColor(client->color);
if (room.hasSeatAwaitingReconnect()) {
    room.clearDisconnectDeadlines();   // cancel countdown; NOT soft-disconnect
}
room.session().endGame(winner, "player_resigned");
const auto events = room.session().drainEvents();

// Per-recipient state (NOT appendBroadcast — different reasons)
push(resignerHdl, serializeGameStateJson(..., "ok", "you_resigned"));
push(opponentHdl, serializeGameStateJson(..., "ok", "opponent_resigned"));
for (spectator : room.spectators())
    push(spectator, serializeGameStateJson(..., "ok", "player_resigned"));

finishEndedMatch(room, matchId, &result.messages);  // existing teardown
```

**Reuse chain (no duplicated win/loss logic):**

- [`GameSession::endGame`](src/server/GameSession.cpp) → `forceGameOver()` + `GameEnded` on bus
- [`RatingSubscriber`](src/bus/RatingSubscriber.cpp) → `UserService::applyGameResult` (same as `disconnect_timeout` test in [`RoomManagerWaitingTest.cpp`](tests/RoomManagerWaitingTest.cpp))
- [`finishEndedMatch`](src/server/RoomManager.cpp) → `clearDisconnectDeadlines` if needed → `clearConnectedSeats` → `eraseRoom` → `detachSpectators` (`match_gone`) → `releaseLiveCode`

**No `markSeatDisconnected`, no `OpponentDisconnected` messages, no 20s timer.**

### Soft-disconnect / reconnect interaction

| Scenario | Expected behavior |
|---|---|
| Resigner is connected | Allowed even if opponent awaiting reconnect |
| Resigner is disconnected (soft-disconnect) | Cannot send `LEAVE_ROOM`; must reconnect first or wait for timeout |
| After resign, disconnected opponent reconnects | Room gone; `tryRebind` finds no seat; stays `Authenticated` in lobby |
| Stale `opponent_disconnected` countdown after resign | Impossible — room erased; client transitions on final `state` with `gameOver` |
| Moves after resign | Room gone → `match_gone` |

### `onMessage` safety net

[`WebSocketServer::onMessage`](src/server/WebSocketServer.cpp) already wraps the handler in `try/catch` → `serializeRecoverableInternalErrorJson`. New `leaveSpectator` / `resignSeat` bodies stay exception-safe (no new catch layers). Confirm no `log-and-rethrow`.

### `WebSocketServer` dispatch sketch

Add two intercepts (minimal diff to existing structure):

1. **Viewer block:** `LEAVE_ROOM` → `leaveSpectator`
2. **Seated block (before `handleSeatedCommand`):** `LEAVE_ROOM` → `resignSeat`

Keep existing `preSeat` `LEAVE_ROOM` → `cancelWaitingRoom` unchanged.

---

## 3. Client logic

### LEAVE button visibility

Extend [`RemoteStateSource::isLeaveRoomVisible`](src/client/RemoteStateSource.cpp):

```cpp
return phase_ == MatchPhase::WaitingInRoom
    || phase_ == MatchPhase::Seated           // players (W/B) and spectators (color '?')
    || phase_ == MatchPhase::OpponentDisconnected;  // connected player may resign instead of waiting
```

Hide during `Searching`, `Reconnecting`, `Lobby`, `Disconnected`.

Add helper (private or test-visible):

```cpp
bool requiresLeaveConfirmation() const;  // true for seated player (color != '?') or OpponentDisconnected
bool isSpectating() const;             // phase == Seated && assignedColor_ == '?'
```

### Confirmation dialog

**New files** (mirror [`InternalErrorDialog`](include/client/InternalErrorDialog.h)):

- [`include/client/ResignConfirmDialog.h`](include/client/ResignConfirmDialog.h) — `ResignConfirmDialogAction { Cancel, ConfirmResign }`, `showResignConfirmDialog()`
- [`src/client/ResignConfirmDialog.cpp`](src/client/ResignConfirmDialog.cpp) — Win32 `MessageBox` (or small modal matching project style): *"Are you sure? This will count as a loss."* / Yes / No

**Deferred pattern** (same as internal error — do not block WS thread):

1. [`GraphicsApplication::handleMouseClick`](src/GraphicsApplication.cpp) LEAVE hit → `matchmaker_.requestLeaveRoom()` (unchanged entry)
2. [`WsMatchmaker::requestLeaveRoom`](src/client/IMatchmaker.cpp):
   - If `!isLeaveRoomVisible()` → return
   - If `requiresLeaveConfirmation()` → set `pendingResignConfirm_` on `RemoteStateSource` (new optional flag); **do not send yet**
   - Else (waiting room or spectator) → send `LEAVE_ROOM` immediately
3. [`WsMatchmaker::processPendingDialogs`](src/client/IMatchmaker.cpp) — after internal-error check, drain `pendingResignConfirm_` → `showResignConfirmDialog()` → on `ConfirmResign` only, `client_.send("LEAVE_ROOM")`

**No dialog for:** `WaitingInRoom`, spectator (`color '?'`).

### Post-resign local state

Extend [`RemoteStateSource` State handler](src/client/RemoteStateSource.cpp) (alongside existing `disconnect_timeout` branch, ~lines 273–287):

| `state.reason` | Phase | Status / banner |
|---|---|---|
| `"you_resigned"` | `Lobby` | `"You resigned. Click Play for a new match."` + `GAME OVER` banner |
| `"opponent_resigned"` | `Lobby` | `"Opponent resigned — you win! Click Play for a new match."` |
| `"disconnect_timeout"` | `Disconnected` (unchanged) | Keep existing timeout wording |

Both set `assignedColor_ = '?'`, clear opponent banner, call board clear via lobby transition — **`isPlayVisible()` returns true** (same as normal game-over fix).

**Viewer leave:** existing `room_left` → `enterLobbyStatus()` — already returns to lobby with Play visible.

**Spectator `match_gone` after player resign:** add explicit handler in `Error` branch:

```cpp
if (message.reason == "match_gone" && assignedColor_ == '?') {
    enterLobbyStatus();
    statusLine_ = "Match ended. Click Play or Room.";
}
```

(Also consider `match_gone` when transitioning from spectating — currently generic error string.)

### Opponent UX distinction

| Event | Client phase | User-visible message |
|---|---|---|
| `opponent_disconnected` | `OpponentDisconnected` | Countdown banner: *"Opponent disconnected — resign in Ns"* |
| `disconnect_timeout` | `Disconnected` | *"Opponent resigned (disconnect timeout)…"* |
| `opponent_resigned` (new) | `Lobby` | *"Opponent resigned — you win!…"* — **no countdown phase** |

---

## 4. Tests

### Server — [`tests/RoomManagerWaitingTest.cpp`](tests/RoomManagerWaitingTest.cpp)

**Update existing (behavior change):**

- `"LEAVE_ROOM while Viewer is not_seated and stays Viewer"` → rename/rewrite to **`leaveSpectator removes Viewer, returns Authenticated, match continues`**
  - Setup: live match + spectator via `joinWaitingRoom(third)`
  - Call new `leaveSpectator(third)` (or wire test below)
  - Assert: third → `Authenticated`, `matchId == -1`, `room_left` message, host/guest still `Seated`, spectator count −1, other spectator (if any) unchanged

**New `TEST_CASE` — `"RoomManager seated resign tears down match"`** (mirror [`"RoomManager normal game over tears down room"`](tests/RoomManagerWaitingTest.cpp)):

- Setup: room + 2 seats + optional third spectator
- Record ELO before
- `resignSeat(host)` (or `resignSeat(guest)`)
- Assert:
  - Resigner messages contain `state.reason == "you_resigned"`
  - Opponent messages contain `state.reason == "opponent_resigned"`
  - Spectator gets `player_resigned` state + `match_gone`
  - Both seats → `Authenticated`, `matchId == -1`
  - ELO changed (same direction as `disconnect_timeout` subcase)
  - Live code reusable (`createWaitingRoom(fourth, sameCode)` succeeds)
  - **No** `OpponentDisconnected` messages in outbound set

**New subcases — edge cases:**

| Subcase | Assert |
|---|---|
| Resign while opponent soft-disconnected | Connected seat resigns → opponent wins, reconnect window cleared, no `awaiting_reconnect` on resign path |
| Second `resignSeat` after teardown | `errorReason == "match_gone"` or `not_seated` |
| Resign from `Queued` / lobby | `cancelWaitingRoom` still returns `not_seated` (unchanged) |
| Concurrent resign race (simulated) | First `resignSeat` succeeds; second call on already-cleared seat → `match_gone` / `not_seated`, no crash |

**Optional wire-level test** in [`tests/WebSocketServerSafetyNetTest.cpp`](tests/WebSocketServerSafetyNetTest.cpp):

- Use existing `WebSocketServerTestPeer::invokeOnMessage`
- AUTH → CREATE → JOIN ×2 → JOIN (spectator) → `LEAVE_ROOM` as spectator → assert `room_left`, registry state
- Reuse `CHECK_NOTHROW` pattern for safety-net compatibility

### Client — new [`tests/ResignLeaveClientTest.cpp`](tests/ResignLeaveClientTest.cpp) (or extend `InternalErrorDeserializeTest.cpp`)

STL-only, no Win32 — mirror [`InternalErrorDeserializeTest`](tests/InternalErrorDeserializeTest.cpp):

1. **`requiresLeaveConfirmation` / `isLeaveRoomVisible` matrix** — set phase + color via deserialized messages (`welcome` W vs `'?'`), assert flags
2. **`you_resigned` state → Lobby + status line** — push serialized game-over state, assert phase and `isPlayVisible()`
3. **`opponent_resigned` state → Lobby** — distinct status from `disconnect_timeout`
4. **`pendingResignConfirm` flag** — if using deferred confirm flag, assert it does not change phase until dialog processed (same pattern as `pendingInternalError_`)
5. **Spectator `match_gone` → lobby** — push error, assert `enterLobbyStatus` effects

Register in [`build.bat`](build.bat) and [`CMakeLists.txt`](CMakeLists.txt).

---

## 5. Files to change

| File | Change |
|---|---|
| [`include/server/RoomManager.h`](include/server/RoomManager.h) | Declare `leaveSpectator`, `resignSeat` → `RoomCommandResult` |
| [`src/server/RoomManager.cpp`](src/server/RoomManager.cpp) | Implement both; per-recipient resign broadcasts + `finishEndedMatch` |
| [`src/server/WebSocketServer.cpp`](src/server/WebSocketServer.cpp) | Viewer + Seated `LEAVE_ROOM` intercepts |
| [`include/client/ResignConfirmDialog.h`](include/client/ResignConfirmDialog.h) | **New** — dialog API |
| [`src/client/ResignConfirmDialog.cpp`](src/client/ResignConfirmDialog.cpp) | **New** — Win32 modal |
| [`include/client/RemoteStateSource.h`](include/client/RemoteStateSource.h) | `requiresLeaveConfirmation`, `isSpectating`, pending resign flag accessors |
| [`src/client/RemoteStateSource.cpp`](src/client/RemoteStateSource.cpp) | Visibility, state reason branches, spectator `match_gone` |
| [`include/client/IMatchmaker.h`](include/client/IMatchmaker.h) | No interface change required (optional: document confirm in comment) |
| [`src/client/IMatchmaker.cpp`](src/client/IMatchmaker.cpp) | Confirm gating + `processPendingDialogs` extension |
| [`src/GraphicsApplication.cpp`](src/GraphicsApplication.cpp) | Ensure `processPendingDialogs()` called each frame (verify existing call site) |
| [`tests/RoomManagerWaitingTest.cpp`](tests/RoomManagerWaitingTest.cpp) | Viewer leave + resign teardown + edge subcases; update obsolete Viewer test |
| [`tests/ResignLeaveClientTest.cpp`](tests/ResignLeaveClientTest.cpp) | **New** — client state/flag tests |
| [`tests/WebSocketServerSafetyNetTest.cpp`](tests/WebSocketServerSafetyNetTest.cpp) | Optional viewer LEAVE wire subcase |
| [`build.bat`](build.bat) | Register `ResignConfirmDialog.cpp`, new test source |
| [`CMakeLists.txt`](CMakeLists.txt) | Same registrations |

**No protocol serializer changes required** — existing `serializeGameStateJson` / `serializeRoomLeftJson` accept new reason strings. Deserializer unchanged (opaque strings).

**No changes** to `MatchCoordinator`, `PLAY` cancel path, `GameSession::handleCommand`, or `CommandParser`.

---

## 6. Edge cases (explicit decisions)

| Edge case | Decision |
|---|---|
| **Queued / matchmaking (`PLAY`)** | Unaffected — `LEAVE_ROOM` still hits `preSeat` → `cancelWaitingRoom` → `not_seated`. No queue removal via LEAVE (use disconnect / future cancel if needed). |
| **Waiting room guest** | N/A — only host waits; unchanged. |
| **Both players resign ~simultaneously** | First processed `resignSeat` ends match via `finishEndedMatch`; second arrives with `Authenticated` or `match_gone` — return sane error, no crash. |
| **Spectators when player resigns** | `finishEndedMatch` → `detachSpectators` → `match_gone` (same as normal game-over / timeout). |
| **Connected player resigns while opponent disconnected** | Allowed — opponent wins by forfeit; reconnect timer cleared; no `awaiting_reconnect` for either seat after processing. |
| **Disconnected player “resigns”** | Impossible on wire (cannot send). Client in `Reconnecting` — LEAVE hidden. |
| **Resign vs own soft-disconnect seat** | Resign only from connected sender; disconnected seat cannot send. |
| **Viewer LEAVE vs viewer disconnect** | LEAVE: stays connected, `Authenticated`, `room_left`. Disconnect: connection removed (existing). |
| **Re-AUTH rebind after voluntary resign** | Room erased — no seat to rebind; user lands in lobby. |
| **ELO** | Identical pipeline to `disconnect_timeout` — `GameEnded` + `RatingSubscriber`; verify with before/after ratings in test. |

---

## 7. Verification checklist

After implementation:

```powershell
.\build.bat server-test    # RoomManager resign + viewer leave tests
.\build.bat test           # + ResignLeaveClientTest if registered in main test target
.\build.bat graphics       # manual: spectator LEAVE (no dialog), seated LEAVE (dialog → forfeit)
```

Manual smoke:

1. Two players + one spectator → spectator LEAVE → lobby, match continues
2. Seated player LEAVE → confirm → opponent sees win-by-resign message, ELO updates
3. Disconnect opponent → connected player LEAVE → immediate forfeit (not 20s wait)
4. Post-resign: Play button visible, room code reusable on server
