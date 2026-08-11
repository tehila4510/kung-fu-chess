---
name: Step 2 full closure
overview: "Close remaining Step 2 gaps in four independently buildable sub-steps: document sync hiredis, Redis session-ticket store (NX+EX), client BIND_ROOM, then userId-keyed Redis matchmaking with reconnect-safety. Each sub-step leaves `.\\build.bat server-test` green; implement only after you approve that step."
todos:
  - id: sub1-docs-sync
    content: "Sub-step 1: Document sync hiredis through Step 2; defer BlockingWorkQueue to Step 5 (architecture.mdc, AGENTS.md, agents.mdc, Server_Design.md)"
    status: completed
  - id: sub2-redis-tickets
    content: "Sub-step 2: RedisSessionTicketStore + RedisClient::setNxEx; wire WebSocketServer; gated KFC_REDIS_TEST_URL IT; keep SessionTicketServiceTest on in-memory"
    status: completed
  - id: sub3-bind-room
    content: "Sub-step 3: RemoteStateSource Welcome → BIND_ROOM; explicit RoomBound handling; docs/tests; manual PLAY move check"
    status: completed
  - id: sub4-redis-mm
    content: "Sub-step 4: RedisMatchmakingQueue + MatchCoordinator userId + onClose dequeue + stale-pair requeue policy + rebind regression + MatchCoordinatorTest"
    status: completed
isProject: false
---

# Step 2 full closure (sequenced sub-steps)

Gate: **approve each sub-step before implementation**. Do not start N+1 until N is green and you say so.

```mermaid
flowchart LR
  S1[Sub1 docs sync hiredis] --> S2[Sub2 RedisSessionTicketStore]
  S2 --> S3[Sub3 client BIND_ROOM]
  S1 --> S4[Sub4 Redis matchmaking]
  S3 -.->|order only| S4
```

---

## Sub-step 1 — Sync-vs-async hiredis (docs only)

**Decision (locked):** hiredis stays **synchronous on the calling thread** through the rest of Step 2. `BlockingWorkQueue` + Asio completion posting stays deferred to **Step 5 (threading)**. Sub-steps 2 and 4 follow the same sync pattern as [`RedisRoutingStore`](include/server/redis/RedisRoutingStore.h) → [`RedisClient`](include/server/redis/RedisClient.h).

**Files:**
- [`.cursor/rules/architecture.mdc`](.cursor/rules/architecture.mdc) — Server redis / Util rows: state sync hiredis for Step 2 stores; BlockingWorkQueue = Step 5; replace “matchmaking still local until slice E” only later in sub-step 4
- [`AGENTS.md`](AGENTS.md) + [`.cursor/rules/agents.mdc`](.cursor/rules/agents.mdc) — same wording
- [`Server_Design.md`](Server_Design.md) — concurrency / thread-pool note: bcrypt/DB/hiredis offload is Step 5, not a prerequisite for Step 2 Redis stores

**Verify:** docs review only (no build).

**Manual:** none.

---

## Sub-step 2 — `RedisSessionTicketStore` (NX+EX)

**Behavior:**
- New `RedisSessionTicketStore : ISessionTicketStore` — `tryMarkUsed` via atomic `SET ticket:used:{nonce} 1 NX EX {ttl}`; return true iff SET applied
- Extend [`RedisClient`](include/server/redis/RedisClient.h) with `bool setNxEx(key, value, ttlSeconds)` (sync hiredis)
- [`WebSocketServer`](include/server/WebSocketServer.h): production (`REDIS_URL` live, not `KUNGFU_SERVER_TEST`) owns Redis-backed ticket store; test/CI keeps `InMemorySessionTicketStore`
- [`tests/SessionTicketServiceTest.cpp`](tests/SessionTicketServiceTest.cpp) unchanged (still injects in-memory)

**Files:**
- New: `include/server/redis/RedisSessionTicketStore.h`, `src/server/redis/RedisSessionTicketStore.cpp`
- Edit: `RedisClient.h/.cpp`, `WebSocketServer.h/.cpp`, `build.bat`, `CMakeLists.txt`
- New gated IT (skip if unset): e.g. `tests/RedisSessionTicketStoreTest.cpp` with `KFC_REDIS_TEST_URL` (mirror [`PostgresUserRepositoryTest`](tests/PostgresUserRepositoryTest.cpp) / `KFC_PG_TEST_URL`)
- Docs: architecture / AGENTS redis layer — tickets Redis-backed in production; `.env.example` comment for `KFC_REDIS_TEST_URL` if documented next to other test gates

**Verify:** `.\build.bat server-test` green without Redis; gated IT runs only when `KFC_REDIS_TEST_URL` set.

**Manual (optional):** with Redis up, run server-test with `KFC_REDIS_TEST_URL` set; confirm consume-once / replay.

**Depends on:** sub-step 1.

---

## Sub-step 3 — Client `BIND_ROOM`

**Behavior:**
- In [`RemoteStateSource::applyMessage`](src/client/RemoteStateSource.cpp) `Welcome` (~295): if `client_ != nullptr` and both `message.welcome.roomId` and `message.welcome.sessionTicket` non-empty → `client_->send("BIND_ROOM " + roomId + " " + sessionTicket)` (shape matches [`handleBindRoom`](src/server/WebSocketServer.cpp) ~256)
- Empty ticket (private rooms / `issueTickets=false`) → no send
- Add explicit `RemoteMessageKind::RoomBound` case: log Info (or status line) that bind succeeded; do **not** leave it in `default` silent no-op
- Extend existing welcome / RemoteStateSource tests if present ([`InternalErrorDeserializeTest`](tests/InternalErrorDeserializeTest.cpp) already covers deserialize; add thin RemoteStateSource / send expectation only where harness already supports fakes)

**Files:**
- Primary: `src/client/RemoteStateSource.cpp` (+ header only if new state needed)
- Tests / docs: protocol client note in AGENTS → “BIND_ROOM wired on welcome with ticket”

**Verify:** `.\build.bat server-test` green (server unchanged functionally beyond prior Redis tickets).

**Manual (required for this gap):** production server + Redis → PLAY → seat → `BIND_ROOM` / `room_bound` in logs → move must not return `not_bound`. Exercises Redis `ticket:used:{nonce}` consume-once from sub-step 2.

**Depends on:** sub-step 2.

---

## Sub-step 4 — Redis `IMatchmakingQueue` + reconnect-safety

Preserves ASK invariant: soft-disconnect (~20s) is **seated-only**; those users are **absent** from the queue and from `userToHdl_` until AUTH rebind. Rebind stays username/room-scoped ([`RoomManager::tryRebind`](src/server/RoomManager.cpp) ~648–699) and must never enqueue.

### Locked design choices

| Topic | Choice |
|--------|--------|
| Coordinator key | `userId` (`IMatchmakingQueue::UserId`), resolve via `registry_.hdlForUserId` |
| Production vs CI | Redis queue when Redis live; `InMemoryMatchmakingQueue` under `KUNGFU_SERVER_TEST` / inject |
| Dequeue-on-close | `onClose` calls `removeFromQueue(userId)` (replace `playerId` at [`WebSocketServer.cpp` ~183](src/server/WebSocketServer.cpp)) |
| Not-matchable | `!hdlForUserId(id)` **or** client `state != ClientState::Queued` (covers Seated; soft-disconnect window = no hdl — there is no `ClientState::AwaitingReconnect`) |
| Stale pair after `tryMatch` | **Remove already done by `tryMatch` for both; re-enqueue the live `Queued` side only; leave stale `userId` out; return `Searching`.** Do not silently return Searching with both dropped. |
| Redis keys | `mm:by_elo` ZSET score=rating member=`{userId}`; `mm:meta:{userId}` string `rating|queuedAtMs` for FIFO + timeout (sync ZSET helpers on `RedisClient`) |
| Legacy `MatchQueue` | Keep for existing `MatchQueueTest`; coordinator no longer owns it |

### Work items

**a)** `RedisMatchmakingQueue` implementing [`IMatchmakingQueue`](include/server/redis/IMatchmakingQueue.h) — mirror ELO±window / earliest `queuedAt` / timeout of [`InMemoryMatchmakingQueue`](src/server/redis/InMemoryMatchmakingQueue.cpp). Extend `RedisClient` with needed ZADD/ZREM/ZRANGEBYSCORE/GET/SET/DEL (sync).

**b)** [`MatchCoordinator`](include/server/MatchCoordinator.h): hold `IMatchmakingQueue&`; `play` / `expire` / `removeFromQueue` use `userId`; reject if `userId <= 0`.

**c)** [`WebSocketServer::onClose`](src/server/WebSocketServer.cpp): dequeue by `userId` when `userId > 0` (still safe no-op if not queued).

**d)** After `queue_.tryMatch(joiner)` returns a pair, validate both userIds. If either not-matchable: re-enqueue any side that is still `Queued` with a live hdl; do not re-enqueue stale/absent; return `Searching`. (Fixes today’s “both already removed, Searching” hole at ~47–49.)

**e)** Confirm rebind never touches the queue (existing code). Add comment on `tryRebind` and a regression test: soft-disconnect → rebind AUTH → `queue.contains(userId) == false` and no new enqueue.

**f)** Rewrite [`MatchCoordinatorTest`](tests/MatchCoordinatorTest.cpp) to inject `InMemoryMatchmakingQueue`: (i) enqueue/match by userId, (ii) `removeFromQueue(userId)` simulates close, (iii) stale/missing hdl or non-`Queued` state → cleanup + Searching, live joiner remains queued.

**Files:**
- New: `RedisMatchmakingQueue.h/.cpp`
- Edit: `MatchCoordinator.h/.cpp`, `WebSocketServer.h/.cpp`, `RedisClient.h/.cpp`, `MatchCoordinatorTest.cpp`, optionally thin RoomManager rebind+queue test, `build.bat`, `CMakeLists.txt`
- Docs: architecture/AGENTS — matchmaking Redis-wired; reconnect-safety note (dequeue-on-close by userId; never match non-`Queued` / missing hdl; rebind ≠ queue)

**Verify:** `.\build.bat server-test` green **without** live Redis. Optional gated Redis IT for ZSET pair/expire when `KFC_REDIS_TEST_URL` set.

**Manual:** PLAY → opponent searching → disconnect searcher → confirm removed from matchmaking; seated soft-disconnect within 20s → AUTH reconnect → **no** phantom/double match; then PLAY again only after match ends / lobby.

**Depends on:** sub-step 1. Ordered after 2→3 for ticket priority, not a hard code dependency on 3.

---

## Per-step approval gate

| Step | Approve before coding | Green bar |
|------|----------------------|-----------|
| 1 | docs | review |
| 2 | tickets | `server-test` |
| 3 | BIND_ROOM | `server-test` + manual PLAY move |
| 4 | matchmaking | `server-test` + manual reconnect/queue |

**STOP** — no implementation until you approve a sub-step by number.