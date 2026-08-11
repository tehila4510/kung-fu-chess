---
name: Step 3 Edge Auth
overview: "Architecture plan for Step 3: split the monolithic WebSocketServer into Edge (sockets/AUTH/BIND) and Authoritative (rooms/match/tick) roles connected by Redis Pub/Sub, with a single Auth process + N Edges as the MVP topology. No code in this step — approve before IMPLEMENT."
todos:
  - id: approve-mvp
    content: User approves MVP topology (1 Auth + N Edges) and channel/boundary decisions in this plan
    status: completed
  - id: impl-sub1-docs-role
    content: "IMPLEMENT sub-step 1: SERVER_ROLE + docs scaffolding"
    status: completed
  - id: impl-sub2-redis-pubsub-api
    content: "IMPLEMENT sub-step 2: RedisClient PUBLISH/SUBSCRIBE helpers"
    status: completed
  - id: impl-sub3-userid-seats
    content: "IMPLEMENT later (atomic): MatchRoom/RoomManager userId targets + monolith hdl adapter"
    status: completed
  - id: impl-sub4-relay-port
    content: "IMPLEMENT later (atomic): IRoomCommandRelay + LocalRelay; seated path through port"
    status: completed
  - id: impl-sub5-pubsub-seated
    content: "IMPLEMENT later: Redis Pub/Sub seated command + updates fan-out"
    status: pending
  - id: impl-sub6-control-plane
    content: "IMPLEMENT later (atomic): PLAY/waiting/rebind/disconnect via auth/edge inboxes"
    status: pending
  - id: impl-sub7-smoke-tests
    content: "IMPLEMENT later: dual-process smoke + monolith server-test green"
    status: pending
isProject: false
---

# Step 3 — Edge/Authoritative via Redis Pub/Sub

Based on the ASK map (citations below refer to that map / current call sites). No redesign of game rules, client wire protocol, or Step 5 threading.

## Locked MVP assumption (approve or reject)

**Topology:** one Authoritative process + N Edge processes. `GameAllocator` / `setRoomAuthoritative` still run, but always resolve to this single Auth `CONTAINER_ID`. **Multi-Authoritative room sharding is deferred** (roadmap “Step 10” / later horizontal Auth). Heartbeat/TTL/Void Match stay out of Step 3 (Step 6).

**Deploy shape:** same server binary, role via env `SERVER_ROLE=edge|auth|monolith` (default `monolith` preserves today’s `.\build.bat server-test` path until relay tests exist).

```mermaid
flowchart LR
  Client -->|WebSocket| Edge
  Edge -->|"PUBLISH room:roomId"| RedisPS[Redis_PubSub]
  RedisPS -->|"SUBSCRIBE room:roomId"| Auth
  Auth -->|"PUBLISH room:roomId:updates"| RedisPS
  RedisPS --> Edge
  Edge -->|sendJson| Client
  Edge -->|SET userEdge| RedisKV[Redis_KV]
  Auth -->|SET roomAuth| RedisKV
```

---

## 1. Process boundary (from `WebSocketServer.h` members)

Source list: [`include/server/WebSocketServer.h`](include/server/WebSocketServer.h) ~56–60 (`registry_`, `ticketStore_`/`tickets_`, `matchmakingQueue_`, `matchCoordinator_`, `allocator_`, `roomManager_`) plus ctor peers `users_`/`auth_`/`routingStore_`/`server_`.

| Member / concern | Ends up | Notes |
|---|---|---|
| `WsServer server_`, `sendJson`/`sendAll`, open/close/message | **Edge** | Only Edge accepts WebSockets. |
| `ConnectionRegistry registry_` | **Edge** | Per ASK §2: connection FSM + `ClientConn` (incl. `matchId`, `roomBound`). Auth must **not** store `ConnectionHdl`. |
| `AuthController auth_`, `UserService users_`, `PostgresUserRepository` | **Edge** for login/register (admission). Auth keeps a **separate** `UserService`+repo only for `RatingSubscriber` ELO on `GameEnded` (already Auth-side today via `MatchRoom`). |
| `SessionTicketService tickets_` + `ISessionTicketStore` | **Both** (same Redis store): **issue** on Auth at seat assignment; **validate/consume** on Edge in `handleBindRoom` (ASK §3 / `WebSocketServer.cpp:270–308`). |
| `IRoutingStore` / `RedisRoutingStore` | **Both** (shared Redis): Edge `setUserEdge`/`clearUserEdge` (ASK: `333,358,209`); Auth `setRoomAuthoritative`/`clearRoomAuthoritative` (ASK: `RoomManager.cpp:241,152`); Edge also **reads** `getRoomAuthoritative` only if needed for diagnostics — subscription is by `roomId`, not by Auth id, for MVP. |
| `IMatchmakingQueue` / `RedisMatchmakingQueue` | **Authoritative** (invoked by `MatchCoordinator`) | Queue data already global in Redis (Step 2); Edge does not enqueue. |
| `MatchCoordinator matchCoordinator_` | **Authoritative** | Per `Server_Design.md` / `architecture.mdc`. **Partial redesign:** stop returning `ConnectionHdl` pairs; match by `userId` only; notify Edges via Pub/Sub (see §2 control plane). |
| `GameAllocator allocator_` | **Authoritative** | MVP always picks the lone Auth container. |
| `RoomManager roomManager_` + `MatchRoom` / tick | **Authoritative** | Owns `rooms_`, waiting rooms, soft-disconnect, rebind-by-`userId`, `tickAll`. |
| `MatchRoom` seat fields `white_`/`black_` `ConnectionHdl` | **Split / replace** | Replace primary seat identity with `userId` (+ username/rating as today). Spectators: `userId` list (or edge-local only — see private rooms). Soft-disconnect/rebind already keyed by `userId` (`MatchRoom.cpp:192+`); drop hdl overwrite as the cross-process truth. |
| Tick timer `onTick` | **Authoritative** only | Edge has no game tick. Matchmaking expire stays with Auth `MatchCoordinator::expire` (Auth publishes `match_not_found` to waiting users’ Edges). |

**`WebSocketServer` itself:** split into role facades (or one class gated by `SERVER_ROLE`) — Edge handlers vs Auth subscriber/tick. Monolith mode keeps today’s in-process call chain for CI.

---

## 2. Command relay (Edge → Authoritative)

**Choice: Redis Pub/Sub** (not lists/streams). Justified by locked `Server_Design.md` §2: fire-and-forget OK because 50ms tick resyncs state; already the Redis stack for routing/MM/tickets; no NATS. Lists/streams would add consumer-group complexity without Step-3 need.

**Channels (inbound to Auth):**
- Seated / room-scoped: `room:{roomId}` (design literal).
- Pre-room control (PLAY / CREATE_ROOM / JOIN_ROOM / LEAVE waiting / AUTH-rebind request / Edge disconnect notice): `auth:{authContainerId}:inbox` (MVP: single known Auth id from env/`alloc:containers`).

**Payload shape (JSON envelope, English keys):**
```text
{ "type": "seat_command"|"play"|"create_room"|"join_room"|"leave_room"|"bind_notice"|"disconnect"|"rebind",
  "roomId": "...",          // when known
  "userId": 123,
  "edgeId": "edge-1",
  "wire": "WMe2e4",         // raw client line for seat_command
  "code": "...",            // room codes when relevant
  "username": "...", "rating": 1200   // for rebind/create context
}
```

**Replace call chain:** ASK `onMessage → handleSeatedCommand → rooms_.find(matchId)` (`RoomManager.cpp:704–732`).

Post-split seated path:
1. Edge: client `Seated` + `roomBound` → read `ClientConn.matchId` / `boundRoomId` as **routing key only** (string `roomId`).
2. Edge: `PUBLISH room:{roomId}` with `{type:seat_command, userId, wire, edgeId}`.
3. Auth: subscriber → `RoomManager` API keyed by `roomId` + `userId` (color from seat map), **not** by `ConnectionHdl`.
4. No local `rooms_` on Edge.

**`ClientConn.matchId` post-split:** routing key + fan-out filter only (ASK §5). Never a local `MatchRoom*` / `rooms_.find`.

---

## 3. Broadcast relay (Authoritative → Edge)

**Replace:** `appendBroadcast` direct `OutboundMessage{hdl, payload}` (`RoomManager.cpp:95–108`).

**Channels:**
- Room fan-out: `room:{roomId}:updates` — Auth publishes after commands/ticks/teardown (same JSON payloads clients already expect: `state`, `opponent_disconnected`, errors, etc., plus thin envelope `{roomId, payloads:[{userId?, body}]}` or repeat body with optional `targetUserIds`).
- Unicast before/without room subscribe (welcome + ticket, `match_not_found`, auth errors from Auth): `edge:{edgeId}:inbox` — Auth resolves `edgeId` via existing **`IRoutingStore::getUserEdge(userId)`** (ASK reuse of maps; do not invent parallel user→edge tables).

**How Edge knows what to subscribe:**
- On seat assignment / successful `BIND_ROOM`: Edge `SUBSCRIBE room:{roomId}:updates`.
- On match teardown / leave / clear seat: `UNSUBSCRIBE`.
- Edge always `SUBSCRIBE edge:{ownContainerId}:inbox` at boot.
- Fan-out: for room updates, deliver to local clients where `ClientConn.matchId` matches `roomId` (and spectators with that `matchId`); for inbox unicast, `registry_.hdlForUserId(userId)` → `sendJson`.

**Routing maps reused:** `userId→edge` (Edge writes, Auth reads for unicast); `roomId→auth` (Auth writes on create — MVP always self; future multi-Auth). No new “who is in room” Redis set required for MVP if Edge tracks local membership via `ClientConn` and Auth embeds `targetUserIds` when subset delivery is needed.

**`MatchRoom` / `RoomManager` change:** `appendBroadcast` builds logical targets (`userId` list or “all seats+spectators”) → Auth publish helper; Edge performs hdl lookup.

---

## 4. Ticket validation and AUTH stay on Edge

Confirmed per your prompt / ASK:
- **`handleBindRoom` + `SessionTicketService::validate`** stay Edge (`WebSocketServer.cpp:270–308, 501–503`) — gate socket↔room binding, not game rules.
- **Ticket issue** moves with seat creation to Auth (`RoomManager::createMatch` / rebind issue sites `264–265`, `676`) — tickets travel Edge←Auth via `edge:{id}:inbox` welcome payload, then client `BIND_ROOM` as today.
- **AUTH `loginOrRegister`** stays Edge; soft **rebind** becomes Edge AUTH success → Pub/Sub `rebind` to Auth → Auth `tryRebind` by `userId` → inbox/room updates → Edge `setSeated` / `setRoomBound` as today.

Private rooms (`issueTickets=false` auto-bind): Auth still creates room; Edge may auto-set `roomBound` when welcome has empty ticket (current client behavior) and still subscribe to `room:{id}:updates`.

---

## 5. What does NOT move (ASK Redis/Postgres table)

| Call site | Stays |
|---|---|
| Postgres login/register via `AuthController` | **Edge** |
| Postgres ELO via `RatingSubscriber` → `UserService::applyGameResult` | **Authoritative** (already on `MatchRoom`) |
| `RedisMatchmakingQueue` enqueue/tryMatch/expire | **Authoritative** (`MatchCoordinator`) |
| Ticket store `tryMarkUsed` | **Edge** (validate path) |
| Ticket HMAC issue | **Authoritative** (seat path) |
| `setUserEdge` / `clearUserEdge` | **Edge** |
| `setRoomAuthoritative` / `clearRoomAuthoritative` | **Authoritative** |

Split forces **transport** moves (hdls → Pub/Sub), not relocation of these persistence responsibilities — except ticket **issue** vs **validate** already split across Auth/Edge as above (same Redis ticket store).

---

## 6. Control-plane flows (MVP)

**PLAY:** Edge validates pre-seat FSM → `PUBLISH auth:{id}:inbox` `{type:play,userId,...}` → Auth `MatchCoordinator::play`-by-userId → on match `createMatch` (no hdls) + `setRoomAuthoritative` + issue tickets → `PUBLISH edge:{whiteEdge}:inbox` / `edge:{blackEdge}:inbox` welcomes → Edges set `Seated`+`matchId`, send welcome/state to sockets → clients `BIND_ROOM` → Edges validate + `SUBSCRIBE room:{id}:updates`.

**Seated move:** Edge publish `room:{id}` → Auth `handleSeatedCommand`-by-userId → publish `room:{id}:updates` → Edges fan-out.

**Disconnect:** Edge `onClose` → publish `{type:disconnect,userId,roomId}` → Auth `markSeatDisconnected` → updates channel (opponent countdown). Rebind as in §4.

**Spectator / private waiting:** keep semantics; waiting-room state lives on Auth `RoomManager` (already); Edge relays CREATE/JOIN/LEAVE; live JOIN spectator → Auth adds spectator `userId`, Edge sets `Viewer`+`matchId` and subscribes updates.

---

## 7. What Step 3 does not include

- Multi-Auth sharding / load-aware allocator
- Heartbeat/TTL, fencing, Void Match (Step 6)
- hiredis offload / strands / thread pool (Step 5) — Pub/Sub receive may use a dedicated Redis subscription connection/thread **only as thin I/O**, posting into Auth/Edge Asio `io_context` (document as minimal exception; full pool still Step 5)
- Client protocol / `RemoteStateSource` changes (relay is server-side only)
- NATS, Redis Streams

---

## 8. Eventual IMPLEMENT sequence (flag atomic multi-part steps)

Gate each sub-step before coding (same style as Step 2 plan). **Atomic** = must land as one mergeable unit or monolith stays broken.

1. **Docs + role env scaffolding** (`SERVER_ROLE`, architecture.mdc / AGENTS / Server_Design Step 3 “current code” note) — non-atomic.
2. **`RedisClient` PUBLISH + SUBSCRIBE API** (sync publish; subscribe loop on dedicated connection posting callbacks to Asio) — can ship behind unused helpers; tests with fake bus optional.
3. **Atomic: `MatchRoom`/`RoomManager` seat identity by `userId`** — remove reliance on `ConnectionHdl` for broadcast/disconnect/rebind targets; introduce `OutboundTarget{userId}` (or equivalent); monolith adapter maps userId→hdl via `ConnectionRegistry` so `server-test` stays green **in the same change**. Why atomic: half-migrated `appendBroadcast` cannot mix hdl and userId.
4. **Atomic: seated command path via in-process “bus” port** (`IRoomCommandRelay` with `LocalRelay` = today’s direct call) — Edge-shaped handler depends on port; Auth-shaped handler is `RoomManager`. Why atomic: cannot leave `onMessage` calling `handleSeatedCommand` while also requiring relay for role=edge.
5. **Redis Pub/Sub relay implementing the port** + Edge subscribe/unsubscribe on bind/teardown — first real Edge↔Auth for **seated moves only** (PLAY still local/monolith or Auth-colocated).
6. **Atomic: PLAY/createMatch/waiting/rebind/disconnect over control inbox** — `MatchCoordinator` returns userIds; welcomes via `edge:{id}:inbox`; Edge applies registry seating. Why atomic: createMatch without hdls + MatchCoordinator API + Edge seating application are one behavior.
7. **Dual-process smoke** (1 Auth + 1–2 Edges) + keep `SERVER_ROLE=monolith` for existing tests; add thin relay unit tests with fake pub/sub.
8. **Doc sync** — locked-in Step 3 “done for MVP” vs multi-Auth deferred.

---

## 9. Approval checkpoints

Approve or reject before IMPLEMENT:
1. MVP = **1 Auth + N Edges** (this plan).
2. **Pub/Sub** channels `room:{id}` / `room:{id}:updates` + `auth:{id}:inbox` / `edge:{id}:inbox`.
3. **MatchCoordinator + RoomManager on Auth**; **registry + AUTH + BIND on Edge**; ticket issue Auth / validate Edge.
4. **Atomic** items in §8 (especially userId seat identity + PLAY control plane).
