---
name: Online seated board input
overview: "Architecture-only design for seated online board interaction: a new RemoteBoardInput implementing the existing IBoardInput, local selection + RuleEngine highlights from remote snapshots, color-gated UX, and wire move/jump via WebSocketClient.send — with zero changes to rules/ or engine/."
todos: []
isProject: false
---

# Online Seated Board Input (Architecture Only)

## Current baseline (already shipped)

- [`IBoardInput`](include/graphics/IBoardInput.h) is the right abstraction: `handleClick` / selection / `legalMovesFromSelection`. Online today injects [`NoOpBoardInput`](src/graphics/IBoardInput.cpp) in [`runOnline`](src/graphics_main.cpp).
- [`GraphicsApplication`](src/GraphicsApplication.cpp) already routes clicks through `boardInput_` and draws overlays from `legalMovesFromSelection()` — **no app branching needed**.
- [`RemoteStateSource::assignedColor()`](include/client/RemoteStateSource.h) is set from `welcome` (`{"type":"welcome","color":"W",...}`) but unused by input.
- Wire format already exists server-side: `WMe2e4` / `WJe2` via [`parseWireCommand`](src/protocol/CommandParser.cpp); [`WebSocketClient::send`](include/client/WebSocketClient.h) is ready.
- This game is **realtime** (no turn clock). “Your turn” = “you may only move your assigned color,” subject to server rest / in-flight rules.

```mermaid
flowchart LR
  Click[MouseClick] --> GA[GraphicsApplication]
  GA --> BMI[BoardMapper.pixelToCell]
  BMI --> RBI[RemoteBoardInput]
  RBI -->|selection FSM| Sel[local selection_]
  RBI -->|"WMe2e4 / WJe2"| WS[WebSocketClient.send]
  RBI -->|RuleEngine.legalMoves| Overlay[legalMovesFromSelection]
  WS --> Server[GameSession]
  Server -->|state JSON| Queue[InboundMessageQueue]
  Queue --> RSS[RemoteStateSource.advance]
  RSS -->|snapshot motions rests| RBI
```

---

## 1. Click → wire command (reuse IBoardInput; do not replace)

**Decision: keep `IBoardInput` unchanged. Add a new implementation; retire `NoOpBoardInput` from the seated online path.**

| Piece | Role |
|-------|------|
| `IBoardInput` | Unchanged API — already sufficient |
| `LocalBoardInput` | Offline only (unchanged) |
| `NoOpBoardInput` | Keep for tests / stubs; **not** used in `runOnline` once this ships |
| **`client::RemoteBoardInput`** | New — seated online input |

**Why extend-by-implementation, not replace/extend the interface:** `GraphicsApplication` already depends only on `IBoardInput`. Adding methods would force offline changes for no gain. Selection + legal-move queries are already on the interface.

### `RemoteBoardInput` responsibilities

- **Owns selection state** privately (`bool hasSelection_`, `Position selection_`) — mirror [`Controller::click`](src/input/Controller.cpp) FSM, but read cells from `RemoteStateSource::getSnapshot()` instead of `GameEngine`.
- **Does not** use `Controller` or local `GameEngine`.
- Injected deps (composition root in `graphics_main`):
  - `WebSocketClient&` — `send(...)`
  - `RemoteStateSource&` — snapshot, motions, rests, `assignedColor()`, phase
  - optional: owned or injected `RuleEngine` for overlays (see §2)

### Click pipeline

1. `BoardMapper::pixelToCell(x, y)` (already called path via `handleClick(click, mapper)`).
2. Off-board single-click → clear selection (same as offline).
3. Double-click → jump intent: if cell has **own-color** piece and seated →  
   `send(std::string(1, assignedColor) + "J" + positionToSquare(cell, rows))`  
   Example: `WJe2`. Clear selection on send.
4. Single-click FSM (against remote snapshot tokens `wP`/`bK`):
   - No selection + empty → ignore
   - No selection + **own** piece → select
   - No selection + enemy piece → ignore (UX gate)
   - Same cell → clear
   - Another own-color piece → retarget selection
   - Else → move intent: clear selection, then  
     `send(color + "M" + fromSq + toSq)`  
     Example: `WMe2e4`
5. Encoding uses existing [`protocol::positionToSquare`](include/protocol/Algebraic.h). Add a tiny **client-side wire builder** in `protocol/` (e.g. `formatWireMove` / `formatWireJump`) so encoding is not scattered — **parser stays server-side; this is the missing inverse**.

### Composition wiring (`runOnline`)

```
WebSocketClient client;
RemoteStateSource frameSource(...);
WsMatchmaker matchmaker(client, frameSource);
RemoteBoardInput boardInput(client, frameSource);  // replaces NoOpBoardInput
GraphicsApplication(..., boardInput, ...);
```

`GraphicsApplication` stays mode-agnostic.

---

## 2. Legal-move highlights via read-only `RuleEngine`

**Decision: use `RuleEngine` as a local, stateless highlighter. No changes to `rules/` or `engine/`.**

Confirmations from the codebase:

- [`RuleEngine::legalMoves(const Board&, from, airborne)`](include/rules/RuleEngine.h) depends only on `Board` + piece strategies — **not** on `GameEngine` / realtime.
- Offline path today: `LocalBoardInput` → `GameEngine::legalMovesFrom` → `RuleEngine` (engine only adds rest gate + airborne from arbiter).

### Online highlight algorithm (inside `RemoteBoardInput::legalMovesFromSelection`)

1. If no selection or not seated → `{}`.
2. Build `Board` from `snapshot.cells` (same pattern as offline layout → board helpers).
3. If selected cell appears in `activeRests()` → `{}` (client UX parity with engine rest gate; **not** a rules change).
4. Build `airborne` from remote motions where `from == to` (in-place jumps), as `AirborneOccupant{at, piece}` — same convention as `GameEngine::airborneForValidation`.
5. Return `ruleEngine_.legalMoves(board, selection, airborne)`.

`GraphicsApplication::buildLegalMoveOverlays` already maps those positions to green dots / red capture rings — **no Renderer change**.

### What this deliberately does **not** simulate

- Authoritative rest/cooldown timers (only filters using latest `rests` snapshot).
- `move_in_flight` per color (server still rejects; optional later: hide overlays / block send if own color already has a motion in `activeMotions()`).
- Full local realtime arbiter.

**Flag:** zero modifications required under `rules/` or `engine/`. Only new consumer code in `client/` (+ composition).

---

## 3. Assigned color / “turn” enforcement

**Source of truth for seat color:** `welcome` → `RemoteStateSource::assignedColor()` (`'W'` or `'B'`).

**There is no turn field** in `GameSnapshot` — Kung Fu Chess is simultaneous. Enforcement is **own-color only**, plus server realtime gates.

| Check | Where | Authoritative? |
|-------|--------|----------------|
| Only select / jump own color (`token[0]` vs `assignedColor`, case-normalized `w`/`W`) | `RemoteBoardInput` | UX only |
| Only send when `phase == Seated` and `assignedColor != '?'` | `RemoteBoardInput` | UX only |
| Wrong color on wire, not your piece, resting, in flight, illegal geometry | `GameSession` / `GameEngine` | **Authoritative** |

**Recommended default (hybrid):**

- **Client-side:** refuse to select enemy pieces; ignore move intents when not seated / no color.
- **Still send** destination clicks once an own piece is selected (do not re-validate full RuleEngine before send — overlays are advisory).
- **Always** treat server `state` with `status: "rejected"` as the real answer.

Do **not** “always send every click including enemy selection” — that produces useless `not_your_piece` / noise. Do **not** pretend the client is authoritative.

---

## 4. Rejected / error move UI feedback

Server does **not** send a separate error frame for bad moves. Both players get a full `state` broadcast:

```json
{"type":"state","status":"rejected","reason":"illegal_piece_move", ...board...}
```

Today [`RemoteStateSource`](src/client/RemoteStateSource.cpp) applies the board but overwrites status to `"Playing as W"` and **drops** `status`/`reason` for UX.

**Proposed default for this increment:**

1. On send, clear local selection immediately (mirror `Controller`, which clears before `requestMove`).
2. When `RemoteStateSource` applies a state with `status == "rejected"`:
   - Set `statusLine_` to something like `Move rejected: illegal_piece_move` (use server `reason`).
   - Keep board/motions/rests from that message (board unchanged on reject anyway).
3. On next accepted `status == "ok"` (or any non-reject state), restore normal `"Playing as W"` status line.
4. No modal, no flash banner in this increment (status line is already rendered in the Play chrome / HUD path).
5. Selection stays cleared — player re-selects to retry (matches offline reject → selection cleared behavior).

Optional later: brief banner via existing `bannerText_` — not required for the first seated-input ship.

---

## Layer / file impact (when implementing later)

| Area | Change |
|------|--------|
| `client/RemoteBoardInput.{h,cpp}` | New `IBoardInput` impl |
| `protocol/` | Small `formatWireMove` / `formatWireJump` helpers |
| `RemoteStateSource` | Surface reject into `statusLine_` (and maybe `lastRejectReason()` if useful) |
| `graphics_main.cpp` | Wire `RemoteBoardInput` instead of `NoOp` |
| `build.bat` / `CMakeLists.txt` | Register new `.cpp` |
| `agents.mdc` / `AGENTS.md` / `architecture.mdc` | Document online input path |
| `model/`, `rules/`, `realtime/`, `engine/` | **No changes** |
| `GraphicsApplication` / `IBoardInput` API | **No changes** (preferred) |

---

## Open questions (need your decision before implementation)

1. **Color / illegal click policy:** Confirm hybrid default (own-color select only; send destinations; server authoritative), or prefer “always send and only show server rejects,” or stricter client gate (also block send if RuleEngine says illegal / piece resting / own motion in flight)?

2. **Reject UX:** Confirm status-line + clear-on-send, or prefer **keep selection** after reject so the player can click another destination without re-selecting? Want a short GAME-OVER-style flash/banner for rejects?

3. **In-flight / rest client gates:** For this increment, only filter resting squares for **highlights**, or also **block send** when the selected piece is resting or that color already has a motion in the remote `motions` list?

4. **Jump online:** Include double-click → `WJe2` in this same increment, or moves-only first?

5. **Wire helper location:** OK to add `formatWireMove`/`formatWireJump` under `protocol/`, or keep encoding private/static inside `RemoteBoardInput`?

6. **Class placement/name:** Prefer `client::RemoteBoardInput` (next to WS) vs `graphics::RemoteBoardInput` (next to `LocalBoardInput`)?
