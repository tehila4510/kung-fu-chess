---
name: Spectator architecture
overview: Architecture-only design for seating JOIN_ROOM on a live room code as ClientState::Viewer with a MatchRoom-owned spectator list, piggybacking existing state/welcome OutboundMessages via appendBroadcast — never touching white/black soft-disconnect paths.
todos:
  - id: matchroom-spectators
    content: Add MatchRoom spectators_ list + add/remove helpers; never wire into soft-disconnect/rebind
    status: completed
  - id: append-broadcast
    content: Extend appendBroadcast to fan out same payload to spectators; leave countdown sends seat-only
    status: completed
  - id: join-live-spectate
    content: Replace live-code room_full in joinWaitingRoom with setViewer(matchId) + list add + welcome('?')/state sync
    status: completed
  - id: registry-viewer-matchid
    content: Store matchId on Viewer connections for O(1) onClose cleanup without using Seated
    status: completed
  - id: onclose-viewer
    content: "WebSocketServer onClose: Viewer branch removes from spectators_ only; Seated soft-disconnect unchanged"
    status: completed
  - id: teardown-clear-viewers
    content: "On eraseRoom/tearDown: notify + Authenticated reset for spectators"
    status: completed
  - id: tests-docs
    content: Update RoomManager waiting tests; add spectator disconnect isolation test; sync AGENTS/rules
    status: completed
isProject: false
---

# Spectator / Viewer seating (Step 2 — Architecture)

Defaults accepted: live read-only board via existing `state`/`welcome` shapes; no chat; no spectator cap; Queued/Playing dual-role left flagged.

## Placement of the spectator list

**Live on `MatchRoom` as a new member, structurally parallel to but never mixed with `white_` / `black_`.**

- Soft-disconnect / rebind / countdown / auto-resign already iterate **only** seat fields ([`MatchRoom.cpp:101–191`](src/server/MatchRoom.cpp), entry gated by `ClientState::Seated` at [`WebSocketServer.cpp:70–72`](src/server/WebSocketServer.cpp)). Constraint #1 is satisfied by **never calling those methods for Viewer handles** and **never storing spectators in seat fields** — not by putting the list on `RoomManager`.
- [`appendBroadcast`](src/server/RoomManager.cpp) already takes `const MatchRoom&` and is the documented TODO site ([`RoomManager.cpp:77–87`](src/server/RoomManager.cpp)). Spectators co-located on the room keep one ownership boundary: `eraseRoom` destroys the room and its list together ([`RoomManager.cpp:107–109`](src/server/RoomManager.cpp)).
- A `RoomManager` map keyed by `matchId` would duplicate match lifetime and force every teardown path (`tearDownMatch`, soft-disconnect erase, `tickAll` erase, `clear`) to sync a second structure — more forgettable, no safety gain for constraint #1.

**Shape (conceptual):** `std::vector<ConnectionHdl> spectators_` (or `owner_less` set) on `MatchRoom`, with add/remove/iterate helpers used only by `RoomManager` join / disconnect / broadcast / teardown. **Forbidden:** any read of `spectators_` inside `markDisconnected`, `tryRebindSeat`, `remainingConnected*`, `hasSeatAwaitingReconnect`, `reconnectDeadlineExpired`, `clearDisconnectDeadlines`.

**Registry coupling for cleanup:** today’s `setViewer` clears `matchId` to `-1` ([`ConnectionRegistry.cpp:87–99`](src/server/ConnectionRegistry.cpp)). Extend that API (same method or a thin sibling) so a seated-as-viewer connection stores `state = Viewer`, `matchId = <live id>`, `color = '?'`. Lookup on disconnect stays O(1); state remains **Viewer**, not **Seated**, so the soft-disconnect branch cannot fire.

```mermaid
flowchart LR
  subgraph matchRoom [MatchRoom]
    W[white_ seat]
    B[black_ seat]
    S[spectators_ list]
  end
  SoftDC[soft-disconnect / rebind / resign] --> W
  SoftDC --> B
  AppendB[appendBroadcast] --> W
  AppendB --> B
  AppendB --> S
  OnCloseViewer[onClose Viewer branch] --> S
```

## Change to `appendBroadcast`

Keep the existing white/black blocks unchanged. After them, for each spectator handle still present in the registry, push the **same** `payload` as an `OutboundMessage`.

- No new sibling method for ongoing ticks/moves — the TODO at [`RoomManager.cpp:86`](src/server/RoomManager.cpp) is exactly this extension.
- Call sites already covered once the helper grows: `handleSeatedCommand` ([`RoomManager.cpp:449–453`](src/server/RoomManager.cpp)), `tickAll` state/`disconnect_timeout` ([`RoomManager.cpp:472–476`](src/server/RoomManager.cpp), [`503–507`](src/server/RoomManager.cpp)).
- Soft-disconnect countdown messages stay **targeted** to `remainingConnectedHdl()` only ([`RoomManager.cpp:376–378`](src/server/RoomManager.cpp), [`486–488`](src/server/RoomManager.cpp)) — do **not** route those through `appendBroadcast`; spectators must not receive or trigger reconnect UX.

## JOIN_ROOM decision tree (live code → spectator)

[`WebSocketServer` JOIN path](src/server/WebSocketServer.cpp) stays: call `joinWaitingRoom`, send error or `sendAll(messages)` ([`186–193`](src/server/WebSocketServer.cpp)). All branching stays inside `RoomManager::joinWaitingRoom` ([`RoomManager.cpp:220+`](src/server/RoomManager.cpp)).

```mermaid
flowchart TD
  Start[JOIN_ROOM code] --> AuthCheck{rejectIfNotAuthenticatedForRoom}
  AuthCheck -->|error| ErrAuth[errorReason only]
  AuthCheck -->|ok| Norm[normalize / validate code]
  Norm -->|invalid| ErrCode[invalid_room_code]
  Norm -->|ok| Waiting{code in waitingByCode_?}
  Waiting -->|yes| SeatBlack[existing: erase waiting, createMatch host+joiner, map liveCode]
  Waiting -->|no| Live{code in liveCodeToMatchId_?}
  Live -->|no| ErrNF[room_not_found]
  Live -->|yes| Spec[SPECTATOR PATH]
  Spec --> SetV[setViewer with matchId, color '?']
  Spec --> AddList[MatchRoom.addSpectator hdl]
  Spec --> Sync[OutboundMessages: welcome color '?' + current state JSON]
  Spec --> Done[return messages; no room_full]
```

**Spectator path details (no code):**

1. Resolve `matchId` from `liveCodeToMatchId_[normalized]` (map already lives for match lifetime — [`RoomManager.cpp:256–257`](src/server/RoomManager.cpp), erased only via `releaseLiveCode` — [`98–109`](src/server/RoomManager.cpp)).
2. If room missing (stale map): `match_gone` / treat as not found — defensive only.
3. `registry_.setViewer(...)` with `matchId` set; **do not** call `setSeated`.
4. Append hdl to `MatchRoom::spectators_`.
5. Build outbound sync mirroring player seat sync shape ([`createMatch` welcome+state](src/server/RoomManager.cpp) at `149–158`):
   - `serializeWelcomeJson('?')` — same type/shape ([`StateSerializer.cpp:89–95`](src/protocol/StateSerializer.cpp)); `'?'` keeps `RemoteBoardInput::isOwnPiece` false ([`RemoteBoardInput.cpp:58–62`](src/client/RemoteBoardInput.cpp)).
   - One `serializeGameStateJson(engine, drainEvents or empty, "ok", "welcome")` (or `"spectate"` reason string if useful; type stays `state`).
6. Return those messages; **remove** the current `room_full` return for live codes ([`RoomManager.cpp:235–236`](src/server/RoomManager.cpp)).

`rejectIfNotAuthenticatedForRoom` still blocks existing Viewers from JOIN (`viewer_cannot_play` — [`117–118`](src/server/RoomManager.cpp)) — unchanged per decision #6.

## EventBus vs direct `OutboundMessage`

**Direct `OutboundMessage` delivery only — no EventBus involvement for spectators.**

- Wire path for players is already list → `OutboundMessage` → `WebSocketServer::sendAll` ([`WebSocketServer.cpp:42–46`](src/server/WebSocketServer.cpp)), not Bus-to-socket.
- Per-match Bus subscribers today are in-process side effects (MoveLog / Sound / Rating — [`MatchRoom.cpp:14–20`](src/server/MatchRoom.cpp)). Spectators need the same JSON payload players already get; piggybacking `appendBroadcast` matches that pattern with zero new subscriber type.
- The forward-looking comment on [`EventBus.h:8–10`](include/bus/EventBus.h) is aspirational; using Bus for wire fan-out would invent a second broadcast path beside `appendBroadcast` and violate the no-over-engineering constraint.

Update that EventBus comment in a later docs/impl step to say wire fan-out is `appendBroadcast`, not a Bus spectator listener.

## Spectator disconnect / leave / match teardown

**Disconnect (`onClose`):** add a branch **sibling to**, not inside, the Seated soft-disconnect block:

- Today: WaitingInRoom → cancel; else if Seated → `markSeatDisconnected`; then `removeConnection` ([`WebSocketServer.cpp:66–88`](src/server/WebSocketServer.cpp)). Viewer currently falls through with no match cleanup.
- New: `else if (client.state == ClientState::Viewer && client.matchId >= 0)` → `RoomManager::removeSpectator(matchId, hdl)` which only erases from `spectators_` (and does not touch seat connected flags / deadlines). Then existing `registry_.removeConnection(hdl)`.
- Confirmed separate from Seated path: soft-disconnect predicate stays `state == Seated` only.

**No explicit LEAVE for viewers in this step** — closing the socket is leave. (Optional later `LEAVE_ROOM` while Viewer can call the same remove helper; not required for the slide requirement.)

**Match teardown:** when `eraseRoom` / `tearDownMatch` / disconnect-timeout cleanup runs, before destroying the room: for each spectator, push a final notice (reuse `serializeErrorJson("match_gone")` or the last game-over `state` already sent via `appendBroadcast` when applicable), then registry transition Viewer → Authenticated (clear `matchId`). Must not call `markDisconnected` for those handles.

## Flagged (not designed here)

**Previously Queued / Seated (Playing) also becoming a spectator:** left flagged.

- Queued: `rejectIfNotAuthenticatedForRoom` returns `already_searching` ([`RoomManager.cpp:120–121`](src/server/RoomManager.cpp)) — JOIN cannot spectate without leaving the queue first.
- Seated: JOIN is not in the `preSeat` handler set the same way; Seated traffic goes to `handleSeatedCommand` ([`WebSocketServer.cpp:230–240`](src/server/WebSocketServer.cpp)).
- Single-connection AUTH (`already_logged_in` / rebind — [`WebSocketServer.cpp:117–119`](src/server/WebSocketServer.cpp)) makes a second concurrent spectator session for the same user unreachable under current assumptions. No special dual-role design in this step.

Also out of scope (per your list): spectator chat, count caps, graphics “viewer” chrome wording beyond what `'?'` welcome already implies.

## Files that will change in Step 3 (preview only)

| Area | Files |
|------|--------|
| Spectator storage + broadcast | [`include/server/MatchRoom.h`](include/server/MatchRoom.h), [`src/server/MatchRoom.cpp`](src/server/MatchRoom.cpp), [`src/server/RoomManager.cpp`](src/server/RoomManager.cpp), [`include/server/RoomManager.h`](include/server/RoomManager.h) |
| Registry Viewer+matchId | [`ConnectionRegistry.h/.cpp`](include/server/ConnectionRegistry.h) |
| onClose Viewer cleanup | [`src/server/WebSocketServer.cpp`](src/server/WebSocketServer.cpp) |
| Tests | [`tests/RoomManagerWaitingTest.cpp`](tests/RoomManagerWaitingTest.cpp) (`room_full` → spectator), new/extended soft-disconnect tests proving spectator disconnect ≠ resign |
| Docs sync | [`AGENTS.md`](AGENTS.md), [`.cursor/rules/agents.mdc`](.cursor/rules/agents.mdc), [`architecture.mdc`](.cursor/rules/architecture.mdc) — Viewer stub → live JOIN spectate |

**Do not touch:** `model/`, `rules/`, `realtime/`, `engine/`.

## Stop

No implementation until this architecture is approved.