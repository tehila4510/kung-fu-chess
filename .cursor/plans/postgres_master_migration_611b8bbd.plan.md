---
name: Postgres Master Migration
overview: Architecture proposal to replace SQLite with a single PostgreSQL Master behind a new `IUserRepository`, keeping auth/ELO business logic unchanged. No implementation in this step — design only for approval.
todos:
  - id: iface-iuserrepo
    content: Add IUserRepository; rename SQLite impl; UserService depends on interface
    status: completed
  - id: fake-tests
    content: "FakeUserRepository + DI seam; rewire server-tests off :memory: (Option C)"
    status: completed
  - id: postgres-repo
    content: PostgresUserRepository + USERS_DATABASE_URL + ensureSchema via libpq
    status: completed
  - id: switch-root
    content: WebSocketServer composition root owns Postgres; smoke AUTH/ELO
    status: completed
  - id: remove-sqlite
    content: Drop amalgamation from CMake/build.bat; update README + agent docs
    status: completed
isProject: false
---

# PostgreSQL Master Migration — Architecture Proposal

Aligned with [Server_Design.md](Server_Design.md) §1 (single Master first; persistence swap only; auth interface stays). **No code in this step.**

## Current boundary (unchanged outer layers)

```mermaid
flowchart TD
  AuthCtrl[AuthController]
  RatingSub[RatingSubscriber]
  RoomMgr[RoomManager]
  MatchRoom[MatchRoom]
  UserSvc[UserService]
  Repo[UserRepository SQLite]

  AuthCtrl --> UserSvc
  RatingSub --> UserSvc
  RoomMgr --> UserSvc
  MatchRoom --> RatingSub
  UserSvc --> Repo
```

Target: insert `IUserRepository` under `UserService`; swap SQLite for `PostgresUserRepository` at the composition root only.

---

## 1. `IUserRepository` interface

**New header:** [`include/auth/IUserRepository.h`](include/auth/IUserRepository.h)

Pure virtual surface matching today’s concrete API ([`UserRepository.h`](include/auth/UserRepository.h) lines 20–25):

- `virtual bool findByUsername(const std::string& username, std::string& outHash, int& outRating) const = 0`
- `virtual void insertUser(const std::string& username, const std::string& passwordHash, int rating) = 0`
- `virtual int getRating(const std::string& username) const = 0`
- `virtual void setRating(const std::string& username, int rating) = 0`
- `virtual ~IUserRepository() = default`

**Who changes:**

| Component | Change |
|-----------|--------|
| [`UserService.h`](include/auth/UserService.h) / `.cpp` | `UserRepository&` → `IUserRepository&`; include interface header instead of concrete |
| [`WebSocketServer.h`](include/server/WebSocketServer.h) / `.cpp` | Own concrete `PostgresUserRepository` (or temporary SQLite impl during sequencing); pass as `IUserRepository&` into `UserService` |
| Concrete repos | `SqliteUserRepository` (rename of today’s class during transition) and `PostgresUserRepository` implement the interface |

**Who does NOT change (confirmed):**

- [`PasswordHasher`](include/auth/PasswordHasher.h) — still called only from `UserService`
- [`Elo`](include/auth/Elo.h) — pure math via `UserService::applyGameResult`
- [`AuthController`](include/auth/AuthController.h) — depends on `UserService&` only
- [`RatingSubscriber`](include/bus/RatingSubscriber.h) — depends on `UserService&` only
- [`MatchRoom`](include/server/MatchRoom.h) / [`RoomManager`](include/server/RoomManager.h) — `UserService&` only

Header vs `.cpp` rule: interface is declarations-only in the `.h`; no inline method bodies beyond `= default` / `= 0`.

---

## 2. `PostgresUserRepository` shape

**Files:** `include/auth/PostgresUserRepository.h`, `src/auth/PostgresUserRepository.cpp`

**Ownership:** Holds `PGconn*` (opaque in header as `void*`, or include `libpq-fe.h` only in `.cpp` — prefer **libpq only in `.cpp`**, same pattern as today’s `sqlite3.h` confinement).

**Ctor:** Takes connection URI string → `PQconnectdb` → throw `std::runtime_error` on failure → `ensureSchema()`.

**Dtor:** `PQfinish`.

**`ensureSchema` (startup, no migration tooling):**

```sql
CREATE TABLE IF NOT EXISTS users (
  username TEXT PRIMARY KEY NOT NULL,
  password_hash TEXT NOT NULL,
  rating INTEGER NOT NULL DEFAULT 1200
);
```

PostgreSQL accepts this dialect for this stage (TEXT/INTEGER are fine). Still inline in ctor, consistent with current SQLite behavior and Server_Design “gradual” first step.

**Method → libpq mapping:**

| Method | SQL | Notes |
|--------|-----|--------|
| `findByUsername` | `SELECT password_hash, rating FROM users WHERE username = $1` | `PQexecParams`; check `PGRES_TUPLES_OK`; 0 rows → `false` |
| `insertUser` | `INSERT INTO users (username, password_hash, rating) VALUES ($1, $2, $3)` | `PQexecParams`; expect `PGRES_COMMAND_OK` |
| `getRating` | reuse `findByUsername` | same as today |
| `setRating` | `UPDATE users SET rating = $1 WHERE username = $2` | After OK, `PQcmdTuples(res) == "0"` → `invalid_argument("unknown user")` (replaces `sqlite3_changes`) |

**Placeholder change:** SQLite `?` → PostgreSQL `$1`, `$2`, `$3`.

**Errors:** Map non-OK statuses via `PQerrorMessage` into `std::runtime_error` (mirror `throwIfNotOk` helper). No try-catch inside repo (throw-up policy).

**Not in this class:** bcrypt, ELO, wire parsing.

---

## 3. Configuration

**Replace** `USERS_DB_PATH` with a single URI env key (one Master, one users DB for now; move-log store stays out of scope):

| Key | Purpose | Example fallback |
|-----|---------|------------------|
| `USERS_DATABASE_URL` | libpq connection URI | `postgresql://localhost:5432/kungfu_users` |

**Rationale:** Mirrors old `USERS_*` naming; one string for host/port/db/user/password/ssl; easy to document; ready for later a separate history URL without renaming this one.

**Where read:**

- [`.env.example`](.env.example): remove `USERS_DB_PATH=data/users.db`; add `USERS_DATABASE_URL=postgresql://localhost:5432/kungfu_users` (plus short comment that server must call `loadDotEnv` first — already true in [`server_main.cpp`](src/server_main.cpp))
- [`WebSocketServer` ctor](src/server/WebSocketServer.cpp): today `envOr("USERS_DB_PATH", "data/users.db")` → `envOr("USERS_DATABASE_URL", kDefaultUsersDatabaseUrl)` passed into `PostgresUserRepository`
- Optional ctor override `dbPath` used by tests today becomes `databaseUrl` (or tests stop passing URLs and use fakes — see §5)

**Keep unchanged:** `BCRYPT_WORK_FACTOR`, `ELO_K`, `ELO_INITIAL_RATING`.

Update agent docs ([`agents.mdc`](.cursor/rules/agents.mdc), [`AGENTS.md`](AGENTS.md), [`architecture.mdc`](.cursor/rules/architecture.mdc)) when Env key / auth persistence wording changes (SQLite → PostgreSQL Master).

---

## 4. Build system

### CMake ([`CMakeLists.txt`](CMakeLists.txt) ~136–250)

**Remove:**

- `SQLITE_DIR` / existence check on `sqlite3.c`
- `add_library(sqlite3_amalgamation …)`
- Links: `sqlite3_amalgamation` from `KungFuChessServer` and `KungFuChessServerTests`
- Include of `${SQLITE_DIR}`

**Add:**

```cmake
find_package(PostgreSQL REQUIRED)
# link both targets:
target_link_libraries(KungFuChessServer PRIVATE PostgreSQL::PostgreSQL …)
target_link_libraries(KungFuChessServerTests PRIVATE PostgreSQL::PostgreSQL …)
```

Sources: add `src/auth/PostgresUserRepository.cpp`; drop SQLite-only compile of amalgamation. Keep `bcrypt_vendored` as today.

**Windows note:** `find_package(PostgreSQL)` expects PostgreSQL client install or vcpkg (`libpq`). Document in README: install Postgres (or vcpkg `libpq`) and set `PostgreSQL_ROOT` / PATH if CMake cannot find it. Prefer **dynamic** `libpq.dll` (default on Windows installers).

### [`build.bat`](build.bat) (`:do_server` / `:do_server_test`)

**Remove:** checks for `third_party\sqlite\sqlite3.c`; `gcc -c sqlite3.c`; link `build\sqlite3.o`; `-Ithird_party\sqlite`.

**Add:**

- Require `libpq` on the machine (env `LIBPQ_ROOT` or documented default, e.g. `C:\Program Files\PostgreSQL\16`)
- Compile flags: `-I"%LIBPQ_ROOT%\include"`
- Link: `-L"%LIBPQ_ROOT%\lib" -lpq` (plus existing `ws2_32` etc.)
- After build: copy or document that `libpq.dll` (+ typically `libssl`/`libcrypto`/`libintl` depending on the Postgres build) must sit next to `KungFuChessServer.exe` or on `PATH`

**Windows-specific risks to call out in README:**

- Amalgamation was zero-install; libpq is an **external** dependency
- DLL hell if multiple Postgres versions on PATH
- Server tests that hit real PG need a running instance; unit tests with a fake do not (recommended path in §5)

Do **not** vendor full libpq into `third_party/` in this stage (large; conflicts with dual SSL stacks). Document install steps like the current README SQLite download section, but for Postgres client libs.

---

## 5. Test strategy — options (decide on approval)

Today five touch points use SQLite `:memory:` / file reopen ([`UserServiceAuthTest.cpp`](tests/UserServiceAuthTest.cpp), [`MatchRoomSoftDisconnectTest.cpp`](tests/MatchRoomSoftDisconnectTest.cpp), [`RoomManagerWaitingTest.cpp`](tests/RoomManagerWaitingTest.cpp), [`WebSocketServerSafetyNetTest.cpp`](tests/WebSocketServerSafetyNetTest.cpp)).

### Option A — In-memory `FakeUserRepository` (unit) + drop file-reopen as SQLite-specific

- Implement `FakeUserRepository : IUserRepository` with `unordered_map` (username → hash + rating) under `tests/` or `include/auth/` test helper
- All four server-layer tests inject the fake via `UserService` / `WebSocketServer` ctor taking `IUserRepository&` **or** a test ctor/`WebSocketServer` overload that accepts an injected repo
- **Delete or rewrite** “rating survives reopen” as a pure fake round-trip (no disk) — persistence against real PG is Option B/C

**Pros:** No Postgres required for `server-test`; fast; CI-friendly; matches “engine STL-only” spirit for most tests.  
**Cons:** Does not prove libpq/SQL/schema; WebSocketServer currently **owns** `UserRepository` — needs a small DI seam (inject `unique_ptr<IUserRepository>` or test-only setter).

### Option B — Real disposable Postgres for all auth-touching tests

- CI/local: Docker `postgres:16` or local service; `USERS_DATABASE_URL` points at a throwaway DB; truncate/`DROP SCHEMA` per case
- Replace `:memory:` with real URL; keep a true reopen/persistence test against PG

**Pros:** High confidence in SQL/libpq.  
**Cons:** `server-test` hard-requires Postgres + credentials; slower; Windows Docker friction; flaky if port busy.

### Option C — Hybrid (recommended default)

| Test | Approach |
|------|----------|
| `UserServiceAuthTest` login/register/bad password + ELO formula | **FakeUserRepository** |
| `MatchRoomSoftDisconnectTest` | **Fake** (only needs `UserService` for `RatingSubscriber`) |
| `RoomManagerWaitingTest` | **Fake** |
| `WebSocketServerSafetyNetTest` | **Fake** injected into server (safety net is about throw handling, not SQL) |
| New or rewritten `PostgresUserRepository` persistence test | **Real PG**, gated: run only if `USERS_DATABASE_URL` / `KFC_PG_TEST_URL` is set; otherwise `SKIP` / not registered |

**Pros:** Default `.\build.bat server-test` stays zero-Postgres; one optional integration test proves Master wiring.  
**Cons:** Two fixtures to maintain; DI seam on `WebSocketServer` still required for fakes.

**Recommendation for this migration:** **Option C**, with Fake as the default path and one optional PG integration test. That matches “Master swap first” without blocking the existing Windows MinGW workflow on Docker.

*(Approval should explicitly confirm A, B, or C — sequencing below assumes **C**.)*

---

## 6. Migration sequencing (always compiling)

Assumes test **Option C**. Each step should leave `server` / `server-test` green.

```mermaid
flowchart LR
  S1[1_Interface_plus_SqliteImpl]
  S2[2_Fake_and_rewire_tests]
  S3[3_PostgresRepo_plus_Env]
  S4[4_Switch_composition_root]
  S5[5_Remove_SQLite_build]
  S1 --> S2 --> S3 --> S4 --> S5
```

1. **Introduce `IUserRepository`; rename today’s class to `SqliteUserRepository`** implementing it. Point `UserService` at `IUserRepository&`. `WebSocketServer` still constructs/owns `SqliteUserRepository` with `USERS_DB_PATH`. Build still links amalgamation. No Postgres yet.

2. **Add `FakeUserRepository`; rewire the four/five tests** off `:memory:`. Add DI so `WebSocketServer` can take `std::unique_ptr<IUserRepository>` (production default = Sqlite for this step). Drop SQLite-specific file reopen test or replace with fake assertion. `server-test` no longer needs `:memory:` semantics.

3. **Add `PostgresUserRepository` + `USERS_DATABASE_URL` in `.env.example` / Env read helpers.** Still not used by default composition root. Optional compile/link of libpq begins here (CMake `find_package`; build.bat LIBPQ) **while still linking sqlite** — dual-link briefly is OK on Windows if both resolve.

4. **Switch composition root** to own `PostgresUserRepository(envOr("USERS_DATABASE_URL", …))`. Remove `USERS_DB_PATH` usage. Manual smoke: AUTH register/login + one game end ELO against local Postgres.

5. **Remove SQLite:** delete amalgamation compile/link, `SqliteUserRepository` sources (or leave unused — prefer delete to avoid two backends), README sqlite download section → Postgres client install + DLL note. Update architecture/agent docs. Optional PG integration test behind env gate.

**Docs touch (same effort, last step):** `Server_Design.md` already says Master-first — no decision change; sync [`architecture.mdc`](.cursor/rules/architecture.mdc) / AGENTS “SQLite” → “PostgreSQL Master via `IUserRepository` / `PostgresUserRepository`”.

---

## Out of scope (this stage)

- Read replicas, sharding, connection pooling (e.g. PgBouncer)
- Separate move-log database
- Migration tooling / versioned SQL files
- Moving bcrypt/DB off the io thread (Server_Design §6.3 thread pool — later)
- Changing AUTH wire protocol or `UserService` register-or-login semantics

---

## Approval checkpoint

Please confirm:

1. Overall design (interface + Postgres repo + Env URI) — accept / adjust names  
2. Test strategy: **A / B / C** (plan default **C**)  
3. Then explicitly approve implementation before any code changes
