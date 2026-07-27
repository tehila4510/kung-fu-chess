---
name: Fix game-over and WAIT bugs
overview: "Fix two single-threaded correctness bugs: (1) tear down finished matches after normal game over and restore client lobby UX, and (2) reject client-initiated WAIT on the wire since tickAll already advances simulation time. No concurrency or unrelated refactors."
todos:
  - id: bug1-server
    content: Add RoomManager::finishEndedMatch; call from tickAll and handleSeatedCommand after broadcast
    status: completed
  - id: bug1-client
    content: "RemoteStateSource: transition to Lobby + isPlayVisible on normal gameOver state"
    status: completed
  - id: bug1-tests
    content: "RoomManagerWaitingTest: friend peer + normal game-over teardown SUBCASEs (handleSeatedCommand + tickAll + code reuse)"
    status: completed
  - id: bug2-server
    content: "GameSession: reject Wait with wait_not_allowed; CommandParser: kMaxWireWaitMs cap → wait_too_long"
    status: completed
  - id: bug2-tests
    content: Add GameSessionWireTest.cpp; register in build.bat/CMakeLists.txt; run server-test
    status: completed
isProject: false
---

# Fix Normal Game-Over Teardown and Wire WAIT Abuse

## Preconditions confirmed (WAIT strategy)

**Automatic `tickAll` is sufficient for real gameplay.** [`WebSocketServer::onTick`](src/server/WebSocketServer.cpp) calls `roomManager_.tickAll(tickMs_)` every `SERVER_TICK_MS` (default 50ms). Each call runs `GameSession::tick(ms)` → `engine_.wait(ms)`, which advances motions, rests, and arrivals identically to a manual `WAIT`.

**The graphics client never sends `WAIT`.** [`RemoteBoardInput`](src/client/RemoteBoardInput.cpp) only sends `formatWireMove` / `formatWireJump`. Online animation is driven by server `state` JSON (motions/rests/progress), not client clock skips.

**`WAIT` on the wire is a protocol/console artifact.** Stdin [`ScriptRunner`](src/texttests/ScriptRunner.cpp) calls `GameEngine::wait` directly — it does **not** go through `GameSession::handleCommand`. Rejecting wire `WAIT` does not break console tests.

**Decision:** Bug 2 fix = **reject all wire `WAIT`** in `GameSession::handleCommand` with reason `wait_not_allowed`. Add a **parser-level upper bound** (`wait_too_long`) as defense-in-depth for malformed input only (no legitimate wire path remains).

---

## Bug 1: Normal game-over room teardown

### Root cause (two gaps)

1. **`tickAll`:** Teardown only when `!wasOver && nowOver && room.hasSeatAwaitingReconnect()` ([`RoomManager.cpp` L587–593](src/server/RoomManager.cpp)). Normal wins (both seats connected) never match.
2. **`handleSeatedCommand`:** Never erases after a command that ends the game (e.g. `WAIT` completing a capture, or a future move ending the game in one handler). If game ends here, the **next** `tickAll` sees `wasOver == nowOver == true`, so the transition branch never fires either.

### Server change: unified post-game teardown helper

Add a **private** method on [`RoomManager`](include/server/RoomManager.h) (declaration in header, body in `.cpp`):

```cpp
void RoomManager::finishEndedMatch(MatchRoom& room, int matchId,
                                   std::vector<OutboundMessage>* out);
```

Behavior (reuse existing primitives — no new teardown semantics):

1. If `room.hasSeatAwaitingReconnect()` → `room.clearDisconnectDeadlines()` (preserves existing soft-disconnect king-capture behavior).
2. `clearConnectedSeats(room)` → registry back to `Authenticated` (enables new `PLAY`).
3. `eraseRoom(matchId, out)` → `releaseLiveCode`, `detachSpectators` (`match_gone`), erase from `rooms_`.

**Do not call before final broadcast.** ELO must complete first.

### Where to call it

#### A) `tickAll` — after broadcast, before loop end

Current loop structure ([L534–598](src/server/RoomManager.cpp)):

```
for each room:
  [soft-disconnect timeout branch → endGame, broadcast, clearConnectedSeats, roomsToErase, continue]
  [soft-disconnect countdown messages]
  wasOver = engine.isGameOver()
  sessionResult = session.tick(ms)
  nowOver = engine.isGameOver()
  [optional broadcast if events/motion/rest activity]
  [OLD: !wasOver && nowOver && hasSeatAwaitingReconnect → teardown]
```

**Replace** the old L587–593 block with:

```cpp
if (nowOver && !room.hasSeatAwaitingReconnect()) {
    finishEndedMatch(room, matchId, &out);
} else if (!wasOver && nowOver && room.hasSeatAwaitingReconnect()) {
    finishEndedMatch(room, matchId, &out);
}
```

These two conditions can be collapsed to **`if (nowOver && (!room.hasSeatAwaitingReconnect() || !wasOver))`** — equivalent to “game is over and either (a) no reconnect window, or (b) just transitioned to over during reconnect.” While `hasSeatAwaitingReconnect()` is true and game was already over, neither branch fires (timeout branch handles that path separately).

**Ordering vs ELO/broadcast (tick path):**

```mermaid
sequenceDiagram
    participant Tick as tickAll
    participant Session as GameSession
    participant Bus as EventBus/RatingSubscriber
    participant Out as Outbound JSON

    Tick->>Session: tick(ms)
    Session->>Bus: publish GameEnded etc
    Bus->>Bus: applyGameResult ELO
    Session-->>Tick: sessionResult + events
    Tick->>Out: appendBroadcast state JSON
    Note over Tick: finishEndedMatch AFTER broadcast
    Tick->>Tick: clearConnectedSeats + eraseRoom
```

`RatingSubscriber::onEvent` already catches SQLite errors ([`RatingSubscriber.cpp`](src/bus/RatingSubscriber.cpp)); ELO completes synchronously during `tick`/`handleCommand` before broadcast.

#### B) `handleSeatedCommand` — after broadcast

After existing `appendBroadcast(...)` ([L523–530](src/server/RoomManager.cpp)), add:

```cpp
if (room.session().engine().isGameOver() && !room.hasSeatAwaitingReconnect()) {
    finishEndedMatch(room, client->matchId, &result.messages);
}
```

Capture `wasOver` before `handleCommand` is **not required** with the `nowOver && !awaiting` condition; this also covers the case where game was already over before `STATE` (testable — see tests).

**Use immediate `finishEndedMatch` here** (not `roomsToErase` deferral) because we are not iterating `rooms_`.

### Double-erasure / conflict analysis

| Existing path | Conflict? |
|---------------|-----------|
| Reconnect timeout ([L543–557](src/server/RoomManager.cpp)) | No — `continue` skips tick section; room erased once there |
| Soft-disconnect double drop | No — `DoubleDisconnect` → `eraseRoom` in `markSeatDisconnected`, not via new branch |
| Disconnect after game over (`AlreadyOver`) | No — erases immediately on close |
| New `nowOver` branch | Idempotent if called twice? **`eraseRoom` on missing matchId is safe** (map find fails). Avoid calling `finishEndedMatch` twice same iteration: soft-disconnect timeout uses `continue`; normal path runs once per tick |

**Regression risk:** Soft-disconnect freeze must remain while `hasSeatAwaitingReconnect() && !nowOver`. New branch requires `nowOver` — moves still blocked by existing `awaiting_reconnect` guard ([L518–521](src/server/RoomManager.cpp)). **No change to freeze logic.**

### Client change: [`RemoteStateSource`](src/client/RemoteStateSource.cpp)

**Location:** `applyMessage`, `RemoteMessageKind::State` case ([L225–262](src/client/RemoteStateSource.cpp)).

**Today:** Only `disconnect_timeout` transitions to a Play-able phase ([L249–256](src/client/RemoteStateSource.cpp)). Normal `gameOver` keeps `phase_ == Seated`; [`isPlayVisible()`](src/client/RemoteStateSource.cpp) stays false ([L99–101](src/client/RemoteStateSource.cpp)).

**Add** after processing `snapshot_.gameOver` (and **not** inside the `keepOpponentBanner` path):

```cpp
if (snapshot_.gameOver &&
    message.state.reason != "disconnect_timeout" &&
    phase_ != MatchPhase::OpponentDisconnected) {
    phase_ = MatchPhase::Lobby;
    assignedColor_ = '?';
    opponentSecondsRemaining_ = 0;
    bannerText_ = "GAME OVER";
    statusLine_ = "Game over. Click Play for a new match.";
    // Do NOT clearBoardCache here — keep final board visible for banner/HUD
}
```

**Why Lobby not Disconnected:** WebSocket stays up; matches `match_not_found` UX. `isPlayVisible()` / `isRoomEntryVisible()` already allow Lobby.

**Spectators:** Server `eraseRoom` → `match_gone` error; existing handler sets `Disconnected` / lobby messaging. No change required.

### Bug 1 tests

**File:** [`tests/RoomManagerWaitingTest.cpp`](tests/RoomManagerWaitingTest.cpp)

**Test access:** Add a minimal test peer so tests can force game over without a long checkmate sequence:

- In [`include/server/RoomManager.h`](include/server/RoomManager.h): `friend struct RoomManagerTestPeer;`
- In test anonymous namespace:

```cpp
struct RoomManagerTestPeer {
  static void forceGameOver(RoomManager& rm, int matchId, char winner) {
    rm.rooms_.at(matchId)->session().endGame(winner, "king_captured");
  }
};
```

(`rooms_` is private; only this friend accesses it — test-only struct, not production API.)

**New SUBCASE:** `"normal game over tears down room and frees live code"`

1. `createWaitingRoom(host, "END1")` + `joinWaitingRoom(guest, "END1")` → both `Seated`, same `matchId`.
2. `RoomManagerTestPeer::forceGameOver(f.rooms, matchId, 'W')`.
3. **Path A (handleSeatedCommand):** `handleSeatedCommand(host, "STATE")` → assert:
   - `registry.getClient(host/guest)->state == Authenticated`
   - `registry.getClient(host/guest)->matchId == -1`
   - Spectator variant (optional): third player joined as Viewer receives `match_gone` in messages.
4. **Path B (tickAll):** recreate match with code `"END2"`, forceGameOver, `tickAll(50)` → same registry assertions.
5. **Live code freed:** `createWaitingRoom(third, "END1")` succeeds (code no longer `"room_code_taken"`).
6. **New PLAY allowed:** `registry.setAuthenticated` already done by `clearConnectedSeats`; verify `rejectIfNotAuthenticatedForRoom` would allow `PLAY` (state is `Authenticated`).

**New SUBCASE (client, optional but recommended):** unit-style test in new [`tests/RemoteStateSourceTest.cpp`](tests/RemoteStateSourceTest.cpp) OR doctest block in existing client test if added to `server-test`/`engine-test` build — apply a synthetic `state` JSON with `"gameOver": true, "reason": "king_captured"` and assert `isPlayVisible() == true`. If no client tests in CI today, document manual graphics verification; server-side test is the gate.

---

## Bug 2: Reject wire WAIT (clock abuse / DoS)

### Why not color-prefix `WWAIT`?

Realtime mode has **no turns**. Even with `wrong_color`, either seat can legally send their own color prefix and advance the **shared** clock. Server `tickAll` already advances time. **Full rejection** is the minimal correct fix.

### Server changes

#### [`GameSession::handleCommand`](src/server/GameSession.cpp)

**Current order (problem):**

```210:218:src/server/GameSession.cpp
    if (cmd.kind == protocol::WireCommandKind::Wait) {
        return tick(cmd.waitMs);
    }

    if (cmd.color != playerColor) {
        result.reason = "wrong_color";
```

**New order:**

1. Parse (unchanged).
2. `State` (unchanged).
3. **`Wait` → reject immediately:**

```cpp
if (cmd.kind == protocol::WireCommandKind::Wait) {
    result.accepted = false;
    result.reason = "wait_not_allowed";
    result.events = drainEvents();
    return result;
}
```

4. `wrong_color` gate (unchanged position relative to Move/Jump).
5. Move/Jump (unchanged).

**Response format:** Rejection flows through existing [`RoomManager::handleSeatedCommand`](src/server/RoomManager.cpp) → `serializeGameStateJson(..., status="rejected", reason="wait_not_allowed")` — same shape as `wrong_color` / `not_your_piece`. **Not** a bare `error` JSON (consistent with move rejections).

#### [`parseWireCommand`](src/protocol/CommandParser.cpp) — defense-in-depth cap

Even though `GameSession` rejects all `Wait`, add an upper bound at parse time so malformed/huge values never reach `tick()` if a future caller bypasses the guard:

- Add to [`include/protocol/CommandParser.h`](include/protocol/CommandParser.h):

```cpp
#include "realtime/RealTimeArbiter.h"
// Max meaningful single-step simulation on 8x8:
// max Chebyshev travel (7 cells × 1000ms/cell) + longest rest
static constexpr int kMaxWireWaitMs =
    7 * 1000 + RealTimeArbiter::kLongRestMs;  // = 9500
```

- In `WAIT` parse branch: if `ms > kMaxWireWaitMs` → `result.error = "wait_too_long"` (before `GameSession` would see it).

**Reject vs clamp:** **Reject** with `wait_too_long`. Clamping would silently advance time by a large amount and hide abuse; rejection matches move-rejection style and prevents event-loop blocking.

### Bug 2 tests

**New file:** [`tests/GameSessionWireTest.cpp`](tests/GameSessionWireTest.cpp)

Direct `GameSession` tests (no WebSocket):

| SUBCASE | Command | Assert |
|---------|---------|--------|
| White sends `WAIT 100` | seated `'W'` | `accepted == false`, `reason == "wait_not_allowed"`, engine clock unchanged |
| Black sends `WAIT 100` | seated `'B'` | same (opponent/abuse path) |
| Parser: `WAIT 999999` | parse only | `ok == false`, `error == "wait_too_long"` |
| Parser: `WAIT 9500` | parse only | `ok == true` (parse succeeds; session still rejects with `wait_not_allowed`) |
| White move still works | `WMe2e4` from start | `accepted == true` (regression) |

**Optional integration SUBCASE** in `RoomManagerWaitingTest.cpp`: seated host sends `WAIT 100` via `handleSeatedCommand` → outbound state JSON has `"status":"rejected","reason":"wait_not_allowed"`.

**Register** new test file in [`build.bat`](build.bat) `server-test` source list and [`CMakeLists.txt`](CMakeLists.txt) if server tests are listed there.

**Console/stdin unaffected:** [`ScriptRunner`](src/texttests/ScriptRunner.cpp) uses `engine.wait` directly — no change; existing engine tests remain valid.

---

## Files to change

| File | Bug | Change |
|------|-----|--------|
| [`include/server/RoomManager.h`](include/server/RoomManager.h) | 1 | Declare `finishEndedMatch`; `friend struct RoomManagerTestPeer` |
| [`src/server/RoomManager.cpp`](src/server/RoomManager.cpp) | 1 | Implement helper; call from `tickAll` + `handleSeatedCommand` |
| [`src/client/RemoteStateSource.cpp`](src/client/RemoteStateSource.cpp) | 1 | Lobby transition on normal `gameOver` state |
| [`tests/RoomManagerWaitingTest.cpp`](tests/RoomManagerWaitingTest.cpp) | 1 | Test peer + normal game-over teardown SUBCASEs |
| [`src/server/GameSession.cpp`](src/server/GameSession.cpp) | 2 | Reject `Wait` with `wait_not_allowed` |
| [`include/protocol/CommandParser.h`](include/protocol/CommandParser.h) | 2 | `kMaxWireWaitMs` constant |
| [`src/protocol/CommandParser.cpp`](src/protocol/CommandParser.cpp) | 2 | Enforce cap → `wait_too_long` |
| [`tests/GameSessionWireTest.cpp`](tests/GameSessionWireTest.cpp) | 2 | New tests (create file) |
| [`build.bat`](build.bat) | 2 | Add `GameSessionWireTest.cpp` to `server-test` |
| [`CMakeLists.txt`](CMakeLists.txt) | 2 | Same if server-test target exists |

**No changes:** `WebSocketServer`, `GameEngine`, `ScriptRunner`, `RemoteBoardInput`, `CommandParser` move/jump formats, threading.

---

## Implementation order

```mermaid
flowchart LR
    B1S[Bug1 server RoomManager]
    B1C[Bug1 client RemoteStateSource]
    B1T[Bug1 tests]
    B2S[Bug2 GameSession + parser cap]
    B2T[Bug2 tests]
    B1S --> B1C
    B1C --> B1T
    B1T --> B2S
    B2S --> B2T
```

1. **Bug 1 server** (`finishEndedMatch`, both call sites) — core leak fix.
2. **Bug 1 client** (`RemoteStateSource`) — depends on server sending final `state` before erase (already does).
3. **Bug 1 tests** — verify server teardown + code reuse.
4. **Bug 2 server** — independent of Bug 1; placed after so early tests can still use `WAIT` if needed (tests use `forceGameOver` + `STATE`, not `WAIT`).
5. **Bug 2 tests** + build registration.

---

## Regression risk and affected existing tests

| Area | Risk | Mitigation |
|------|------|------------|
| [`RoomManagerWaitingTest.cpp`](tests/RoomManagerWaitingTest.cpp) soft-disconnect / timeout / rebind | Medium | New branch gated on `nowOver`; freeze still `awaiting_reconnect` guard; run full `server-test` |
| [`MatchRoomSoftDisconnectTest.cpp`](tests/MatchRoomSoftDisconnectTest.cpp) | Low | MatchRoom unchanged |
| [`MatchCoordinatorTest.cpp`](tests/MatchCoordinatorTest.cpp) | None | Untouched |
| [`CommandParserTest.cpp`](tests/CommandParserTest.cpp) | Low | Add WAIT parse tests only |
| [`tests/disconnect_reconnect_wire_test.py`](tests/disconnect_reconnect_wire_test.py) | Low | Does not use WAIT |
| Graphics online manual | Low | Verify Play button appears after king capture |

**Highest-risk scenario:** Erasing a room while soft-disconnect is active but game **not** over — prevented by `nowOver` requirement. Erasing during active reconnect countdown before game ends — still blocked.

---

## Verification checklist (post-implementation)

- `.\build.bat server-test` — all pass including new SUBCASEs
- Manual: two clients, play to king capture → both return to lobby UI, Play works, same room code can be recreated
- Manual: soft-disconnect / rebind / timeout still work (or run Python wire test)
- Malicious client: `WAIT 999999` → rejected quickly, server stays responsive
