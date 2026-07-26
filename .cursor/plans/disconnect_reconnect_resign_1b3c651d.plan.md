---
name: Disconnect Reconnect Resign
overview: Design for a 20s soft-disconnect grace window with username-only seat rebind, opponent countdown UX, and auto-resign via Bus GameEnded (ELO). Requires one minimal GameEngine seam (`forceGameOver`); no rules/realtime/model API changes.
todos:
  - id: engine-seam
    content: Add GameEngine::forceGameOver + GameSession::endGame(winner, reason) publishing GameEnded disconnect_timeout
    status: completed
  - id: matchroom-soft-disconnect
    content: Add per-seat username/connected/deadline on MatchRoom; RoomManager markDisconnected / tryRebind / tick poll; reject moves in handleSeatedCommand while AwaitingReconnect
    status: completed
  - id: ws-auth-onclose
    content: "WebSocketServer: soft-disconnect onClose; AUTH rebind before fresh login/viewer"
    status: completed
  - id: protocol-messages
    content: Serialize/deserialize opponent_disconnected (secondsRemaining) + opponent_reconnected
    status: completed
  - id: client-reconnect-ux
    content: WebSocketClient reconnect + RemoteStateSource phases/countdown; stop using Play for seat-resume
    status: completed
isProject: false
---

# Disconnect / Countdown / Reconnect / Auto-Resign Design

## Current baseline (what changes)

Today, seated `onClose` immediately calls [`RoomManager::tearDownMatch`](src/server/RoomManager.cpp) → remaining client gets `{"type":"error","reason":"opponent_disconnected"}`, seat cleared, room deleted, **no `GameEnded` / no ELO**. Client transport close injects synthetic `disconnected` and shows Lobby Play — but [`WebSocketClient::connect`](src/client/WebSocketClient.cpp) cannot be called twice, so Play after disconnect is a dead socket.

```mermaid
sequenceDiagram
  participant Soft as SoftDisconnect
  participant Tick as Tick50ms
  participant Auth as handleAuth
  participant Room as MatchRoom
  participant Bus as EventBus

  Soft->>Room: mark seat AwaitingReconnect deadline=now+20s
  Soft-->>Opp: opponent_disconnected secondsRemaining=20
  Note over Soft: removeConnection only; room stays

  loop every 50ms
    Tick->>Room: poll deadline; resync seconds when floor changes
    alt rebind AUTH same username
      Auth->>Room: rebind hdl; clear deadline
      Auth-->>Self: auth_ok + welcome + state
      Auth-->>Opp: opponent_reconnected
    else deadline elapsed one seat
      Tick->>Room: endGame remaining winner
      Room->>Bus: GameEnded disconnect_timeout
      Tick-->>Opp: final state gameOver + tearDown
    else both seats awaiting
      Tick->>Room: tearDown no GameEnded
    end
  end
```

---

## Locked protocol decisions

**Countdown authority:** server-driven. Initial `opponent_disconnected` includes `secondsRemaining: 20`. From the existing 50ms tick, when `floor(remainingMs/1000)` changes, resend the same message with the new value. Client displays the latest value (local `advance` may interpolate, but server wins). Justification: robust to tab freezes / clock skew; max ~20 extra frames; matches “server owns resign” like [`MatchCoordinator::expire`](src/server/MatchCoordinator.cpp).

**AUTH rebind:** no new credentials/token. Same `AUTH user pass`. After password OK, before `usernameAlreadyConnected` / viewer routing, ask `RoomManager` if that username has an awaiting seat.

**Do not overload `error` for disconnect UX.** Use dedicated types so the remaining player does not stay in a confused Seated+error status line as today.

| Direction | Shape | When |
|-----------|--------|------|
| S→C | `{"type":"opponent_disconnected","secondsRemaining":N}` | Soft-disconnect start + each floored-second change |
| S→C | `{"type":"opponent_reconnected"}` | Successful rebind |
| S→C | Existing `state` with `gameOver: true` (+ events including GameEnded reason) | Timeout resign only |
| S→C | `auth_ok` with `"role":"player"` then immediate `welcome` + full `state` | Rebind path (resume signal = welcome without PLAY) |
| C→S | Unchanged `AUTH user pass` | Fresh login **or** rebind |
| C→S | Unchanged `PLAY` | Fresh matchmaking only — **not** used for resume |

No wire `RESIGN` command in this feature (timeout is server-side only).

---

## 1. Server data model

### MatchRoom — soft seat state (primary home)

[`MatchRoom`](include/server/MatchRoom.h) today stores only hdls + `hasWhite_` / `hasBlack_` and does **not** keep usernames (only [`RatingSubscriber::setSeat`](include/bus/RatingSubscriber.h) does). Add per-seat fields:

```cpp
// Conceptual — implementation detail in MatchRoom
std::string whiteUser_, blackUser_;
bool whiteConnected_ = false, blackConnected_ = false;
std::optional<SteadyClock::time_point> whiteDeadline_, blackDeadline_;
ConnectionHdl white_, black_;  // stale/empty when !connected
```

Seat connection is a **two-value flag**, not a State-pattern class hierarchy:

- `Connected` — live hdl, no deadline
- `AwaitingReconnect` — username retained, deadline set, hdl cleared/ignored

**Why these fields (not a new State machine type):** they are the minimum needed to keep the seat identity across socket death and to poll deadlines on tick. A full State pattern (`Connected`/`DisconnectedCountingDown`/`Resigned` classes) would be over-engineering for two seats × two flags.

**Cheap genericity (keep):** deadline + poll-on-tick mirrors `MatchCoordinator::expire`. Do **not** introduce a shared `DeadlineRegistry` / “offer timeout” framework unless a second caller appears.

### ClientConn / ConnectionRegistry

No new `ClientState` for the disconnected player — their socket is gone, so [`removeConnection`](src/server/ConnectionRegistry.cpp) stays correct.

On **rebind**, new hdl gets normal `setSeated(matchId, color)` with the retained color/matchId.

Adjust `usernameAlreadyConnected` / `seatedCount` only if needed so a soft-disconnected username is **not** treated as still online (it won’t be — connection removed). Rebind lookup must live on **rooms**, not registry.

### AUTH: rebind vs fresh login

Lives in [`WebSocketServer::handleAuth`](src/server/WebSocketServer.cpp), after `auth_.handle` succeeds:

1. `RoomManager::tryRebind(username, hdl)` → if awaiting seat and `now < deadline`:
   - Bind new hdl, clear that seat’s deadline/`AwaitingReconnect`
   - `registry_.setSeated(hdl, matchId, color)` (may need set username/rating first)
   - Outbound: `auth_ok` + `welcome` + current `serializeGameStateJson`
   - Notify opponent: `opponent_reconnected`
   - **Return** — skip viewer / `setAuthenticated` / PLAY path
2. Else existing path: `usernameAlreadyConnected` → `already_logged_in`; else player/viewer as today

**Check:** `MatchRoom` username match + `AwaitingReconnect` + deadline not expired. Password was already verified by `AuthController` — that is the only auth gate (lightweight by design).

### Tick interaction (reuse 50ms timer)

In [`WebSocketServer`](src/server/WebSocketServer.cpp) tick (already calls `matchCoordinator_.expire` then `roomManager_.tickAll`):

Extend [`RoomManager::tickAll`](include/server/RoomManager.h) (or a sibling called first from the same tick) to:

1. **Poll soft-disconnect deadlines** (same shape as queue expire)
2. Emit countdown resync messages when floored seconds change
3. On timeout: resign path (below)
4. Then existing `session.tick(ms)` / state broadcast for rooms still alive

No per-connection `steady_timer`.

### Soft-disconnect entry (`onClose`)

Replace immediate `tearDownMatch` when `Seated`:

1. If match already `session.engine().isGameOver()` → tear down quietly (no second GameEnded; ELO already applied on king capture)
2. Else `RoomManager::markSeatDisconnected(matchId, hdl, now)`:
   - Set that seat `AwaitingReconnect`, deadline = now + 20s, clear hdl
   - If **other** seat already `AwaitingReconnect` → **double-disconnect**: erase room, no GameEnded, no ELO
   - Else notify remaining connected seat: `opponent_disconnected` with `secondsRemaining: 20`
3. `registry_.removeConnection(hdl)` as today

---

## 2. GameEnded without capture — **required engine seam**

### Hard stop (flag)

[`GameEngine`](include/engine/GameEngine.h) has **no** public way to set game-over. `gameState.setGameOver(true)` only runs inside `wait()` on king capture. Publishing `GameEnded` on `session.bus()` alone would update ELO but leave:

- `snapshot().gameOver == false` (client HUD / wire state wrong)
- `requestMove` / `requestJump` still accepting until room tear-down

**Do not quietly work around this** with a forged JSON `gameOver` while the engine stays live.

### Minimal seam (only touch allowed under the constraint)

| Layer | Change | Justification |
|-------|--------|----------------|
| **engine/** | Add `void forceGameOver();` → `gameState.setGameOver(true);` | One-liner; reuses existing private path; enables move rejection + snapshot flag |
| **server/GameSession** | Add `void endGame(char winnerColor, const std::string& reason);` | Calls `engine_.forceGameOver()`, publishes `GameEnded` with scores + reason via existing private `publish` |
| **model/rules/realtime** | **None** | `GameState::setGameOver` already exists |

Timeout path in `RoomManager`:

```text
session.endGame(remainingColor, "disconnect_timeout");
// RatingSubscriber already subscribed → UserService::applyGameResult
broadcast final state (gameOver true)
tearDownMatch / clearSeat for remaining → Authenticated
```

Winner = remaining **connected** seat’s color. Reason string is informational; [`RatingSubscriber`](src/bus/RatingSubscriber.cpp) only needs `event.color` + seats from `setSeat`.

**Not in scope for this seam:** changing how king-capture publishes GameEnded.

---

## 3. Design patterns — what helps vs overkill

| Idea | Verdict |
|------|---------|
| Per-seat Connected / AwaitingReconnect flags + deadline | **Use** — real domain states on `MatchRoom` |
| Full State pattern class hierarchy | **Skip** — two seats, two transitions |
| Deadline poll on 50ms tick (copy MatchCoordinator) | **Use** — already proven |
| Generic multi-feature DeadlineService | **Skip** — only this feature needs it now |
| `GameSession::endGame` as single publisher for non-capture ends | **Use** — keeps Bus publish private; reusable later for explicit resign if added |

---

## 4. Client changes (graphics / remote — no engine)

### Transport reconnect (blocking gap)

[`WebSocketClient`](include/client/WebSocketClient.h) must support reconnect after close: join/reset I/O thread, clear sticky `disconnected_`, allow `connect` again. Without this, seat-resume is impossible.

### Phase model in [`RemoteStateSource`](include/client/RemoteStateSource.h)

Extend beyond Lobby / Searching / Seated / Disconnected:

| Phase | Meaning | UI |
|-------|---------|-----|
| `Seated` | Playing | as today |
| `OpponentDisconnected` | Still seated; waiting on opponent | Banner/status from `secondsRemaining`; board kept; **input frozen** (no moves) |
| `Reconnecting` | Own socket died; attempting resume | “Reconnecting…” — **not** Lobby Play |
| `Disconnected` | Resume failed / window expired / non-resume death | Adapt copy: restart or return Lobby Play for **new** match only |

**Do not reuse “Click Play when reconnected” for seat-resume.** Play = matchmaking. Resume = reconnect + re-AUTH automatically (or one “Reconnect” control that does connect+AUTH, never `PLAY`).

### Freeze during AwaitingReconnect (revision)

While any seat is `AwaitingReconnect`, the match is **frozen for both sides** — no new moves/jumps until reconnect or timeout resign. Board stays visible; countdown banner shows; state sync / `session.tick` stay live (in-flight motions/rests may still resolve — freeze is command-gating only, not an engine clock pause).

**Client (UX gate only — not sufficient alone):**
[`RemoteBoardInput`](src/client/RemoteBoardInput.cpp) already early-returns unless `phase() == MatchPhase::Seated` (`handleClick` / `legalMovesFromSelection`). Keep that: `OpponentDisconnected` is **not** treated as playable. One-line gating — no structural change. Renderer needs no freeze-specific work beyond the planned banner/status line.

**Server (authoritative — required):**
Client-only freeze is **not** enough (bypassed client could still send `WMe2e4`). In [`RoomManager::handleSeatedCommand`](src/server/RoomManager.cpp), after the room is found and **before** `session.handleCommand`:

```text
if (room.hasSeatAwaitingReconnect())  // any seat AwaitingReconnect
    reject with errorReason = "opponent_disconnected"  // or "awaiting_reconnect"
    // reuse existing seated-command reject / serializeErrorJson path — no engine touch
```

Helper on `MatchRoom` (e.g. `bool hasSeatAwaitingReconnect() const`) reads the soft-disconnect flags already in Decision 5. No seat-model change; no double-disconnect change.

### Message handling ([`StateDeserializer`](include/protocol/StateDeserializer.h) + `RemoteStateSource::applyMessage`)

- New kinds: `OpponentDisconnected`, `OpponentReconnected`
- On `opponent_disconnected`: phase → `OpponentDisconnected`, set banner from `secondsRemaining` (update on each resync)
- On `opponent_reconnected`: clear banner, phase → `Seated` (input unfreezes with phase)
- On own transport `disconnected`: start reconnect+AUTH with stored username/password (bootstrap must retain credentials for the session, or prompt again — prefer retain in memory from initial shell AUTH for this lightweight path)
- On successful resume (`welcome` + `state` while expecting rebind): restore `Seated` + color + board cache from state (existing state apply path)
- On timeout: final `state` with `gameOver` → existing GAME OVER banner; then Lobby after tear-down / clear seat messages

[`Renderer`](include/view/Renderer.h) / [`GraphicsApplication`](include/GraphicsApplication.h): keep using `bannerText` / `statusLine` — no engine touch; optional format `"Opponent disconnected — resign in Ns"`.

---

## 5. Edge cases

| Case | Behavior |
|------|----------|
| Rebind vs deadline race | Single-threaded asio handlers: process expire at start of tick; rebind clears deadline before return. If expire wins first → room gone → AUTH is fresh login. If rebind wins → no resign. No dual GameEnded. |
| Same username, other device/IP | **Allowed** (username-only). Still requires password. Landmine: during the 20s window, anyone with the password can steal the seat from another device (same as normal login takeover, but now into a live game). Acceptable for this scope; flag for a future token if needed. |
| Disconnect + king-capture same moment | If `isGameOver()` already → no countdown, tear down only. If capture completes on a tick after soft-disconnect, normal GameEnded fires; cancel disconnect deadline and tear down after game-over broadcast (do not also apply `disconnect_timeout`). |
| Both players disconnect | Second soft-disconnect sees other already awaiting → tear down, **no** GameEnded / no ELO. |
| Disconnect → reconnect → disconnect again | Each soft-disconnect **restarts** a fresh 20s deadline on that seat. Prior countdown cancelled by rebind already. |
| Third party AUTH while one seat awaiting | `seatedCount` may be 1; they become Authenticated and can PLAY into another match (multi-room OK). Rebind check is username-specific so they cannot steal the awaiting seat without that username+password. |
| Viewer routing (`seatedCount >= 2`) | Rebind check **before** viewer branch so the returning player is never forced to Viewer. |

---

## 6. Component-by-component file map

### New files

| File | One-sentence justification |
|------|----------------------------|
| None required for core design | Soft-disconnect state fits on `MatchRoom`; serializers gain functions in existing protocol files. Optional tiny `SeatDisconnect` POD in `MatchRoom.h` only if it keeps the header readable — not a new subsystem. |

### Modified — server

| File | Change |
|------|--------|
| [`include/server/MatchRoom.h`](include/server/MatchRoom.h) / `.cpp` | Usernames, connected flags, deadlines; markDisconnected / rebind / query helpers |
| [`include/server/RoomManager.h`](include/server/RoomManager.h) / `.cpp` | `markSeatDisconnected`, `tryRebind`, deadline poll + countdown outbound in tick; timeout → `endGame` + tearDown; stop immediate tearDown-only path; **reject seated move/jump in `handleSeatedCommand` while any seat AwaitingReconnect** |
| [`include/server/GameSession.h`](include/server/GameSession.h) / `.cpp` | `endGame(winner, reason)` |
| [`include/engine/GameEngine.h`](include/engine/GameEngine.h) / `.cpp` | **`forceGameOver()` — flagged seam** |
| [`src/server/WebSocketServer.cpp`](src/server/WebSocketServer.cpp) | Soft-disconnect in `onClose`; rebind branch in `handleAuth` |
| [`include/protocol/StateSerializer.h`](include/protocol/StateSerializer.h) / `.cpp` | `serializeOpponentDisconnectedJson(seconds)`, `serializeOpponentReconnectedJson()` |
| [`ConnectionRegistry`](include/server/ConnectionRegistry.h) | Possibly `setAuthenticatedThenSeated` helper — only if rebind needs atomic username+seat without going through Authenticated idle |

### Modified — client / protocol deserialize

| File | Change |
|------|--------|
| [`WebSocketClient`](include/client/WebSocketClient.h) / `.cpp` | Reconnect-capable connect/close lifecycle |
| [`SessionBootstrap`](include/client/SessionBootstrap.h) or graphics_main | Retain credentials for re-AUTH; or small `reconnectAuth` helper |
| [`RemoteStateSource`](include/client/RemoteStateSource.h) / `.cpp` | New phases + message handlers + countdown banner |
| [`StateDeserializer`](include/protocol/StateDeserializer.h) / `.cpp` | New message kinds + fields |
| [`RemoteBoardInput`](src/client/RemoteBoardInput.cpp) | Keep playable only when `phase == Seated` (OpponentDisconnected / Reconnecting / Disconnected all blocked) |
| [`IMatchmaker` / `WsMatchmaker`](include/client/IMatchmaker.h) | Expose reconnect vs Play; Play hidden during OpponentDisconnected / Reconnecting |
| [`GraphicsApplication`](src/GraphicsApplication.cpp) | Wire reconnect action if not fully automatic |

### Docs (when implementing)

Update [`AGENTS.md`](AGENTS.md) / [`.cursor/rules/agents.mdc`](.cursor/rules/agents.mdc) disconnect TODO → 20s soft-disconnect + username rebind + `disconnect_timeout` GameEnded.

### Explicitly **out of scope / do not touch**

- `model/` (beyond engine calling existing `setGameOver`)
- `rules/`, `realtime/`
- Engine move/jump/wait logic aside from `forceGameOver`
- New session tokens, fail_handler (close_handler + soft disconnect injection remain enough)
- Wire RESIGN command (can reuse `endGame` later)

---

## 7. Engine-boundary stop summary

**Must touch `engine/`:** add `GameEngine::forceGameOver()` so timeout resign shares move-blocking and snapshot `gameOver` with king-capture.

**Must not touch:** `rules/`, `realtime/`, model public API.

**Resume path:** no engine entry point needed — room + `GameSession` stay alive; client gets a fresh state snapshot only.
