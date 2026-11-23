# Network Designer collaboration backend: analysis for the code designer

_Level: analysis · Analysis 3 of `D:/proj/NetTeamSessionMgr/backend` · Generated 2026-11-22T13:59:21+00:00_

## Goal: a shared, real-time network diagram

Python 3.11 FastAPI + asyncpg service (backend/server.py plus the domain modules auth.py, library.py, rules.py, pages.py) that is the single source of truth for a real-time, multi-user, Visio-like network diagram edited from a Qt 6 C++ client. One server process serves exactly one PostgreSQL database (one 'session'/drawing, DATABASE_URL) as a single shared room. Clients log in over HTTP (/auth/register, /auth/login, /auth/logout) to get an opaque bearer token, then open ws://host:port/ws/{user_id} with Authorization: Bearer. The WebSocket speaks a JSON protocol (versioned v1.x, specified in .claude/skills/sync-protocol/SKILL.md outside this scope) with 18 client actions: LOCK/UNLOCK, CREATE/CREATE_BATCH, UPDATE/UPDATE_BATCH, DELETE, the stencil library (LIBRARY_GET, CATEGORY_*/ITEM_*, personal and shared scope), validation rules (RULES_GET, RULE_*), and pages/layers (PAGES_GET, PAGE_*). Concurrency model: pessimistic object-level leases stored in graph_objects.locked_by/lock_expires_at (TTL 30 s, refreshed by every UPDATE, swept every 5 s), multi-row locks always taken with SELECT ... FOR UPDATE in lexicographically sorted UUID order (CLAUDE.md rule 1, deadlock prevention), optimistic version counters checked against expected_version so per-user undo never overwrites a colleague's newer edit (rule 3), and broadcasts emitted only after commit. Persistence uses JSONB for shape geometry/data. Operational tooling: db_tool.py (create/migrate/backup/restore/copy/drop session databases), manage_users.py (accounts), generate_network.py and perf_check.py (synthetic 3000-node load and latency measurement), and a pytest suite of 59 tests that runs a real uvicorn server against a throwaway PostgreSQL database. Known limits: single process (in-memory room and login throttle, no horizontal scaling), the whole graph is sent on connect, and some broadcast fan-outs are O(objects x clients).

## Overview: the parts and how they fit

The backend is one FastAPI process. The **gateway** accepts HTTP login and the WebSocket; the **protocol** layer validates and dispatches typed messages; the **realtime** room tracks connections and broadcasts; the **graph** engine does locking and edits in PostgreSQL; **auth, library, rules and pages** are persistence modules with typed errors; **schema**, **admin**, **perf** and **tests** support them.

- **Server gateway and app wiring** (`part.gateway`)
- **Protocol messages and dispatch** (`part.protocol`)
- **Connection room and broadcasting** (`part.realtime`)
- **Graph editing and locking engine** (`part.graph`)
- **Accounts and login sessions** (`part.auth`)
- **Stencil library (Shapes catalog)** (`part.library`)
- **Network validation rules** (`part.rules`)
- **Pages and layers** (`part.pages`)
- **Database schema and migrations** (`part.schema`)
- **Administration tools** (`part.admin`)
- **Performance tooling** (`part.perf`)
- **Automated test suite** (`part.tests`)

**Goal and high-level parts**

```mermaid
flowchart TD
  client[Qt client] -->|HTTP auth| gw[Server gateway]
  client <-->|WebSocket JSON| gw
  gw --> proto[Protocol messages and dispatch]
  gw --> auth[Accounts and sessions]
  proto --> graphEng[Graph editing and locking]
  proto --> cat[Catalog handlers]
  cat --> lib[Stencil library]
  cat --> rules[Validation rules]
  cat --> pages[Pages and layers]
  graphEng --> rt[Connection room and broadcast]
  cat --> rt
  rt -->|events| client
  graphEng --> db[(PostgreSQL schema)]
  lib --> db
  rules --> db
  pages --> db
  auth --> db
  admin[Admin tools] --> db
  perf[Perf tooling] --> gw
  tests[Test suite] --> gw
```

## Part: Server gateway and app wiring

server.py lines 1086-1269. lifespan() creates the asyncpg pool (min 1, max DB_POOL_MAX=10, per-connection JSON/JSONB codecs, server-side lock_timeout=DB_LOCK_TIMEOUT_MS 5000 ms), applies the idempotent migrations of library/auth/rules/pages and 007, creates the single ConnectionManager and starts the lock-sweeper task; on shutdown it cancels the sweeper and closes the pool. HTTP endpoints: /health, /auth/register (blocked when VISIO_ALLOW_SIGNUP=0), /auth/login (LoginThrottle, then ALREADY_CONNECTED check performed only after the password succeeded so online status is not leaked), /auth/logout. ws_endpoint() validates the user_id length, accepts first and then closes with 4401 if the bearer token does not belong to that user (so the client can distinguish 'log in again' from network failure), enforces one client per user (4409 if another login session is connected; a reconnect of the same session kicks the stale socket with 4000), registers the Client BEFORE loading the snapshot so no broadcast is lost (clients must ignore OBJECT_UPDATED with version <= known), sends INIT_GRAPH and LIBRARY directly, then starts the writer task and loops receive -> dispatch. Messages of one connection are handled strictly sequentially (await dispatch in the reader loop). On disconnect it releases all of the user's locks only when no other connection of that user remains and broadcasts OBJECT_UNLOCKED. Edge case: the snapshot is sent before start_writer(), so broadcasts arriving while a large snapshot is loaded accumulate in the 5000-entry queue; a very busy room could overflow it and drop the new client.

**Key elements**

- `lifespan` (function): Creates pool, runs ensure_schema of library, auth, rules, pages and the 007 edge-index SQL, creates ConnectionManager, starts the lock-sweeper task; cleans up o...
- `ws_endpoint` (function): Handshake and receive loop described in the part. Binary frames are decoded as UTF-8 with replacement. Locks are released only when the user's last connection i...
- `register / login / logout` (function): Credentials model (extra forbid, max lengths), AUTH_STATUS code->HTTP status, module-level login_throttle. login: throttle check, authenticate, record success/f...
- `connected_elsewhere` (function): True if the user has a connection whose login session hash differs; implements one client per user. Called without an await before register() in ws_endpoint, so...
- `_library_op / _rules_op / _pages_op` (function): Template helpers plus the 11 catalog handlers. library_owner maps scope shared to SHARED_OWNER. Library: personal changes go to the user's other connections, sh...

## Part: Protocol messages and dispatch

server.py lines 57-266 and 1034-1083. Every client->server message is a Pydantic v2 model (extra='ignore', optional req_id int|str) combined into the ClientMessage discriminated union on 'action' and validated once through a module-level TypeAdapter. Limits are declared in the types: IdList 1..MAX_IDS_PER_MESSAGE (20000), port names 1..20 chars, batch item lists 1..20000. CreateItem's model validator enforces that EDGEs have both ends, cannot reference themselves, non-edges carry no ends, and nothing is its own parent. dispatch() parses JSON (INVALID_JSON), validates (INVALID_MESSAGE with the Pydantic error JSON, echoing action/req_id when they can be extracted), looks up HANDLERS[action] and maps DeadlockDetectedError to a DEADLOCK error (logged loudly; should be impossible given sorted locking) and any other exception to INTERNAL_ERROR. Helpers: dumps() (compact JSON with UUID/datetime default), sorted_ids() (canonical lowercase UUID strings, de-duplicated, sorted: identical to PostgreSQL uuid ordering, verified by tests/test_protocol.py), error_event() (uniform ERROR envelope {code, message, action, req_id, ids}). Protocol parity with the C++ client is a project rule (CLAUDE.md rule 2) but is not enforced by code here beyond test_skill_md_examples_validate.

**Key elements**

- `_Msg` (class): Base model of protocol messages: extra fields ignored, optional req_id (int|str|None) echoed in replies.
- `CreateItem` (class): Fields of one CREATE: id, object_type NODE|CONTAINER|EDGE, parent_id, properties, edge-only source/target node ids and ports (default EAST/WEST). After-validato...
- `CreateBatchMsg` (class): CREATE_BATCH (v1.11): 1..20000 CreateItems, all or nothing; items may reference each other.
- `UpdateMsg` (class): UPDATE: id, properties patch (shallow-merged), optional expected_version.
- `UpdateBatchMsg` (class): UPDATE_BATCH (v1.9): 1..20000 UpdateItems (id, properties, expected_version), all or nothing.
- `LockMsg / UnlockMsg / DeleteMsg` (class): LOCK, UNLOCK and DELETE all carry IdList (1..20000 UUIDs). Grouped here; defined at lines 71-73, 137-144.
- `Library, rule and page messages` (class): LibraryGetMsg, CategoryUpsertMsg, CategoryDeleteMsg, ItemUpsertMsg, ItemDeleteMsg (scope personal|shared, default personal), RulesGetMsg, RuleUpsertMsg, RuleDel...
- `ClientMessage union and adapter` (data): Annotated Union of 18 message models with Field(discriminator='action'); client_message_adapter is a module-level TypeAdapter built once (validation cost is pai...
- `dispatch` (function): Parse JSON -> INVALID_JSON; validate -> INVALID_MESSAGE; call handler; DeadlockDetectedError -> DEADLOCK (logged as error); other exceptions -> INTERNAL_ERROR (...
- `HANDLERS` (data): dict action -> handler coroutine, 18 entries; all handlers share the signature (pool, mgr, client, msg).
- `sorted_ids` (function): Returns sorted set of canonical lowercase UUID strings; raises on invalid input. Lexicographic order equals PostgreSQL uuid byte order (tested in test_protocol....
- `error_event / dumps` (function): error_event builds {event: ERROR, code, message, action, req_id, ids}; dumps serializes compactly with UUID/datetime support.

**Protocol message models**

```mermaid
classDiagram
  class _Msg { req_id }
  class CreateItem { id; object_type; parent_id; properties; source_node_id; target_node_id; _check_edge_fields() }
  class CreateMsg
  class CreateBatchMsg { items: CreateItem[1..20000] }
  class UpdateMsg { id; properties; expected_version }
  class UpdateBatchMsg { items: UpdateItem[1..20000] }
  class LockMsg { ids }
  class DeleteMsg { ids }
  class UnlockMsg { ids }
  class CatalogMsgs { scope; expected_version }
  class ClientMessage { discriminator: action }
  _Msg <|-- LockMsg
  _Msg <|-- DeleteMsg
  _Msg <|-- UnlockMsg
  _Msg <|-- UpdateMsg
  _Msg <|-- UpdateBatchMsg
  _Msg <|-- CreateBatchMsg
  _Msg <|-- CatalogMsgs
  CreateItem <|-- CreateMsg
  CreateBatchMsg *-- CreateItem
  ClientMessage o-- _Msg
  ClientMessage o-- CreateMsg
```

## Part: Connection room and broadcasting

server.py lines 269-357. Client wraps one WebSocket with a bounded asyncio.Queue (OUTBOUND_QUEUE_MAX=5000) drained by a single writer task, so producers (own handler, other users' handlers, the sweeper) never interleave sends and per-connection order is preserved. enqueue() is synchronous and non-blocking: when the queue is full the client is marked closed and force-closed with 1013 (slow consumer protection) rather than buffering without bound. kick() closes from another task (reconnect replacement). ConnectionManager is a single shared room: a set of Clients with unicast, send_to_user (all connections of one user, used for personal library sync) and broadcast (optional exclude); each payload is serialized once and the same string is enqueued to every client. user_connected/user_clients are linear scans over all clients. Performance hazard: handle_update_batch broadcasts one OBJECT_UPDATED per object inside a synchronous loop with no await, so the writer tasks cannot drain meanwhile; an UPDATE_BATCH of more than ~5000 objects (allowed up to 20000) would overflow every connected client's queue, including the requester's, and drop them all. CREATE_BATCH avoids this by sending one OBJECTS_CREATED event. State is in-process only: there is no cross-process fan-out, so one server process per database is required.

**Key elements**

- `Client` (class): Per-WebSocket state: user_id, session (token hash), bounded queue (5000), writer task, closed flag. enqueue() non-blocking; on QueueFull logs, marks closed and...
- `ConnectionManager` (class): Single room: set of Clients; register/unregister; user_connected and user_clients are O(clients) scans; unicast, send_to_user (exclude), broadcast (exclude). Se...

**Connection room**

```mermaid
classDiagram
  class ConnectionManager {
    clients: set~Client~
    register(client)
    unregister(client)
    user_clients(user_id)
    unicast(client, payload)
    send_to_user(user_id, payload, exclude)
    broadcast(payload, exclude)
  }
  class Client {
    websocket
    user_id
    session
    queue: Queue(5000)
    enqueue(text)
    kick(code, reason)
    start_writer()
    stop()
  }
  ConnectionManager o-- Client
```

## Part: Graph editing and locking engine

server.py lines 360-898. Data model: graph_objects (NODE, CONTAINER, EDGE; parent_id for container membership; JSONB properties; version; lease columns) plus graph_edges for edge endpoints. load_snapshot reads both tables and pages in one REPEATABLE READ read-only transaction (pages are read through the pool outside that transaction, so they are not strictly part of the same snapshot). OBJECT_COLUMNS hides expired leases by comparing lock_expires_at with clock_timestamp() (not now(), which is frozen at transaction start and would be stale after waiting on a row lock). handle_lock computes the descendant closure with a recursive CTE, locks it with LOCK_ROWS_SQL (ORDER BY id FOR UPDATE), recomputes the closure and retries up to CLOSURE_RETRIES=3 times via _ClosureChanged if a child was attached in between, then fails all-or-nothing with LOCKED/NOT_FOUND/BUSY (LockNotAvailableError from lock_timeout) or sets the lease for the whole closure and sends LOCK_ACK plus OBJECT_LOCKED to others. Note: locking a node does not lock its attached edges; DELETE requires them, so the client must include them. handle_update requires the caller's active lease, checks expected_version (CONFLICT event with current version and properties), shallow-merges properties with jsonb ||, bumps version and refreshes the lease. handle_update_batch does the same for many rows in sorted order with a single UPDATE ... FROM unnest(). handle_create takes FOR KEY SHARE on referenced rows itself, in sorted order, so implicit FK checks cannot deadlock with a sorted DELETE; it validates container parents and non-edge endpoints. handle_create_batch detects parent cycles inside the batch (walk per item, O(n*depth)), KEY SHARE locks outside references, and inserts all objects and all edges with one INSERT ... SELECT FROM unnest() each, so items may reference each other in any order; one OBJECTS_CREATED event in item order. handle_delete uses DELETE_CLOSURE_SQL (descendants plus every edge attached to any of them), requires the caller's lease on the entire closure and relies on ON DELETE CASCADE. release_locks/handle_unlock release only the caller's leases (descendants included); sweep_expired_locks uses FOR UPDATE SKIP LOCKED so it never waits behind active handlers. Minor: in handle_lock the early 'return' on failure commits a transaction that made no writes (comment says rollback; behaviour is equivalent).

**Key elements**

- `load_snapshot` (function): REPEATABLE READ read-only transaction reading all graph_objects (ORDER BY id) and graph_edges, plus pages via the pool. Payload size is O(whole graph) and is se...
- `DESCENDANTS_SQL / DELETE_CLOSURE_SQL / LOCK_ROWS_SQL` (data): Recursive CTEs over parent_id (uses idx_graph_objects_parent_id); delete closure adds edges by source/target (uses the 007 edge indexes); LOCK_ROWS_SQL locks ro...
- `handle_lock` (function): Closure compute -> sorted FOR UPDATE -> recompute (retry on change, max 3) -> all-or-nothing lease for the whole closure. Failures: NOT_FOUND, LOCKED (with hold...
- `handle_update` (function): Single-row FOR UPDATE; NOT_FOUND / LOCK_REQUIRED / CONFLICT (with current_version and current_properties); properties || patch (shallow merge: nested keys such...
- `handle_update_batch` (function): Duplicates rejected; one SELECT ... ORDER BY id FOR UPDATE over sorted ids; checks NOT_FOUND, LOCK_REQUIRED, CONFLICT for the whole batch; one UPDATE FROM unnes...
- `handle_create` (function): Sorted FOR KEY SHARE on referenced ids (parent, ends), type checks (parent must be CONTAINER, ends must not be EDGE), INSERT object (+ graph_edges row for EDGE)...
- `handle_create_batch` (function): In-memory checks first (duplicates, parent cycles within the batch), then KEY SHARE on outside references in sorted order, type checks, ALREADY_EXISTS check, an...
- `handle_delete` (function): Closure = descendants + attached edges; sorted FOR UPDATE; recompute and retry; requires the caller's lease on every row (LOCK_REQUIRED lists those not held); D...
- `release_locks / handle_unlock` (function): Releases only leases held by the user: all of them (disconnect) or the descendant closure of the given ids; rows locked in sorted order before UPDATE. handle_un...
- `sweep_expired_locks / _sweeper_loop` (function): Every SWEEP_INTERVAL_SECONDS (5 s): clears leases with lock_expires_at <= clock_timestamp() using ORDER BY id FOR UPDATE SKIP LOCKED (never blocks behind handle...
- `create_pool / _init_connection` (function): asyncpg pool min 1, max DB_POOL_MAX (default 10), JSON/JSONB codecs, application_name and lock_timeout server settings. The pool size bounds concurrent transact...

## Part: Accounts and login sessions

auth.py (225 lines) plus migrations/003_users.sql. User ids match ^[A-Za-z0-9_.@-]{1,64}$ and are unique case-insensitively (lower(user_id) index), and are the same strings used as locked_by and stencil owner_id, so signing up with a pre-account name claims that user's data (tested). Passwords: 8..256 chars, scrypt N=2^14 r=8 p=1 (~16 MiB, tens of ms) with a 16-byte random salt, stored as 'scrypt$n$r$p$salt$hash'; hashing and verification run in asyncio.to_thread so the event loop is not blocked. authenticate() verifies against a precomputed dummy hash when the user does not exist so both paths take the same time, and returns one message for unknown user and wrong password. Sessions: secrets.token_urlsafe(32), only its SHA-256 is stored, TTL 7 days, expired rows are deleted on every create_session (housekeeping). session_user joins users to reject disabled accounts. set_password and set_disabled end all sessions of the user, but already-open WebSockets are not closed (they stay connected until they disconnect). LoginThrottle is an in-memory sliding window (5 failures per 300 s per case-folded name); it is per process and its dict keys are never evicted (only the deques are trimmed), a slow memory growth with many distinct names.

**Key elements**

- `AuthError` (class): Exception with code and message (INVALID_USER_ID, WEAK_PASSWORD, USER_EXISTS, INVALID_CREDENTIALS, ACCOUNT_DISABLED, NO_SUCH_USER).
- `hash_password / verify_password` (function): scrypt with self-describing parameter string; verify uses hmac.compare_digest and tolerates malformed hashes (False). CPU/memory heavy by design (~16 MiB), so c...
- `authenticate` (function): Constant-shape verification using _DUMMY_HASH for unknown users; same message for both failure kinds; disabled check after the password.
- `create_session / session_user / delete_session` (function): Opaque token, SHA-256 stored, 7-day TTL, expired sessions purged on each login; lookup joins users to exclude disabled accounts and rejects tokens longer than 5...
- `create_user / set_password / set_disabled / list_users` (function): Account mutations; password change and disable delete all sessions in the same transaction.
- `LoginThrottle` (class): Per case-folded name deque of failure timestamps (monotonic); blocked() at >= 5 within 300 s; succeeded() clears. In-memory, per process, keys never evicted.

## Part: Stencil library (Shapes catalog)

library.py (303 lines) plus migrations/002_stencil_library.sql. Two scopes share the same tables: each user's personal library (owner_id = user id) and the team-wide shared catalog (owner_id = SHARED_OWNER = '', which no real user id can equal, so the per-owner checks also keep scopes apart). Categories contain items (shape, width, height, JSONB properties copied into dropped shapes' data, JSONB style). Validation: names 1..128, shape names ^[A-Za-z0-9_-]{1,32}$, dimensions 0<x<=10000, at most 200 properties per item, values <= 2048 chars, at most 500 items per pasted category. ensure_seeded inserts DEFAULT_LIBRARY (Network, Basic Shapes, Containers) once per owner, guarded by stencil_library_seeded with ON CONFLICT DO NOTHING, so deleting everything later is respected; it inserts row by row (about 14 statements, only on first connect). Lock order: category rows first in sorted id order, then the item row, the same order as the delete-category cascade. upsert_item locks both the old and new category, detects a concurrent move (CONFLICT), and re-creates an item deleted concurrently. Items can be bulk-created only when the category is new (paste of a category). Versions are optimistic (expected_version). Errors are LibraryError(code, message, ids). Note: the shared scope is never seeded (ensure_seeded is called only for personal scope).

**Key elements**

- `ItemIn / CategoryIn` (class): Validated payloads; CategoryIn.items only accepted on creation (max 500).
- `LibraryError` (class): code, message, ids; codes NOT_FOUND, CONFLICT, INVALID_MESSAGE, ALREADY_EXISTS.
- `ensure_seeded` (function): Once per owner via stencil_library_seeded insert-or-nothing; inserts DEFAULT_LIBRARY row by row in one transaction.
- `load_library` (function): Two queries (categories, items joined to categories by owner), grouped in Python; ordered by sort_order, name, id.
- `upsert_category / delete_category / upsert_item / delete_item` (function): Ownership-checked, version-checked writes with categories locked before items in sorted order (_lock_owned_categories).

**Domain modules and their errors**

```mermaid
classDiagram
  class library { load_library(); ensure_seeded(); upsert_category(); delete_category(); upsert_item(); delete_item() }
  class rules { load_rules(); ensure_seeded(); upsert_rule(); delete_rule() }
  class pages { load_pages(); upsert_page(); delete_page() }
  class auth { create_user(); authenticate(); create_session(); session_user(); LoginThrottle }
  class CategoryIn
  class ItemIn
  class RuleIn
  class PageIn
  class LayerIn
  class LibraryError
  class RuleError
  class PageError
  class AuthError
  CategoryIn *-- ItemIn
  PageIn *-- LayerIn
  library ..> CategoryIn
  library ..> LibraryError
  rules ..> RuleIn
  rules ..> RuleError
  pages ..> PageIn
  pages ..> PageError
  auth ..> AuthError
```

## Part: Network validation rules

rules.py (156 lines) plus migrations/004_validation_rules.sql. Rules are stored, versioned and broadcast by the server but evaluated only by the clients (Problems pane). RuleIn: kind in 10 RULE_KINDS (unconnected, required, pattern, port_capacity, unique, ends_equal, same_subnet, link_matches_ends, interface_unique, link_required), severity error|warning|info, params validated by _check_params (<=32 keys, list values <=200 entries, scalars only, strings <=1024). ensure_seeded takes LOCK TABLE validation_rules_seeded IN EXCLUSIVE MODE and inserts the 12 DEFAULT_RULES once for the whole database (called on every RULES_GET; the exclusive table lock serializes concurrent first calls but is also taken on every later call, briefly). upsert_rule semantics of expected_version: None = no check, 0 = must not exist yet, n = must be version n; MAX_RULES=500 enforced with COUNT(*) at insert. Every mutation touches a single row (FOR UPDATE), so no ordering issue.

**Key elements**

- `RuleIn` (class): Validated rule payload (kind, severity, params limits).
- `RuleError` (class): code, message, ids; codes CONFLICT, NOT_FOUND, LIMIT.
- `ensure_seeded` (function): Exclusive table lock; inserts the 12 DEFAULT_RULES once per database.
- `load_rules / upsert_rule / delete_rule` (function): Single-row FOR UPDATE, expected_version semantics None/0/n, MAX_RULES limit.

## Part: Pages and layers

pages.py (158 lines) plus migrations/005_pages.sql and 006_page_graphics.sql. A page row holds name, sort_order, a JSONB list of layers (id, name, visible, locked, print, optional #RRGGBB color; ids unique; <=64 layers) and JSONB Data Graphics settings (<=16 items, <=32 KiB serialized; interpreted by clients). Objects belong to a page through properties.page, defaulting to DEFAULT_PAGE_ID 00000000-...-0001 which 005 inserts when the table is empty. upsert_page uses the same expected_version convention as rules and MAX_PAGES=200. delete_page never cascades: the client first deletes the page's objects with normal locked DELETEs (so other users' locks are honoured and the delete is undoable); the server refuses NOT_EMPTY and LAST_PAGE. It locks every page row in id order so two concurrent deletes see a stable count. Performance: the NOT_EMPTY check counts graph_objects with COALESCE(properties->>'page', default) = id, which has no supporting index and scans the whole graph_objects table.

**Key elements**

- `PageIn / LayerIn` (class): Validated page (layers unique, <=64; graphics <=16 items, <=32 KiB) and layer (#RRGGBB color).
- `PageError` (class): code, message, ids; CONFLICT, NOT_FOUND, LIMIT, LAST_PAGE, NOT_EMPTY.
- `load_pages / upsert_page` (function): List ordered by sort_order; upsert with version semantics and MAX_PAGES.
- `delete_page` (function): Locks all page rows in id order, checks version, LAST_PAGE, then NOT_EMPTY via an unindexed JSONB expression count over graph_objects (full scan).

## Part: Database schema and migrations

migrations/001..007 *.sql. All are written to be idempotent (CREATE ... IF NOT EXISTS, ADD COLUMN IF NOT EXISTS, conditional insert) and are applied in three ways: by Docker's docker-entrypoint-initdb.d on first container start (docker-compose.yml mounts the folder), by server.lifespan at every startup (002-007; 001 is assumed to exist), and by db_tool.py apply_migrations (all files in order, 001's '-- Seed' sample rows only for a new database with --sample). There is no migration version table; correctness relies on idempotency. Key constraints: graph_objects.parent_id and graph_edges.* reference graph_objects ON DELETE CASCADE; partial indexes on lock expiry (sweeper) and parent_id (closure CTE); 007 adds indexes on edge source/target, which fixed DELETE closure lookups scanning graph_edges (the comment cites a 2000-object undo of a paste taking seconds).

**Key elements**

- `graph_objects` (data): id UUID PK, object_type CHECK, parent_id self-FK ON DELETE CASCADE, properties JSONB, locked_by VARCHAR(64), lock_expires_at, version, updated_at; partial index...
- `graph_edges` (data): edge_id PK/FK to graph_objects, source/target node FKs ON DELETE CASCADE, ports default EAST/WEST; endpoint indexes added in 007.
- `stencil_categories / stencil_items / stencil_library_seeded` (data): Library tables, items cascade with category.
- `users / user_sessions` (data): Accounts with case-insensitive unique index; sessions keyed by token hash, cascade with user.
- `validation_rules / validation_rules_seeded` (data): Rules with severity check and JSONB params.
- `pages` (data): Pages with JSONB layers; graphics column added by 006; default page inserted when empty.
- `007 edge indexes` (data): Indexes on graph_edges source/target that make delete closures and cascades index lookups.

**Database schema**

```mermaid
erDiagram
  graph_objects ||--o{ graph_objects : "parent_id"
  graph_objects ||--o| graph_edges : "edge_id"
  graph_objects ||--o{ graph_edges : "source/target"
  stencil_categories ||--o{ stencil_items : contains
  users ||--o{ user_sessions : has
  pages ||--o{ graph_objects : "properties.page (logical)"
  validation_rules {
    uuid id
    string kind
    jsonb params
    int version
  }
  graph_objects {
    uuid id
    string object_type
    jsonb properties
    string locked_by
    timestamptz lock_expires_at
    int version
  }
```

## Part: Administration tools

db_tool.py (313 lines) and manage_users.py (83 lines), argparse CLIs run from the backend folder. db_tool treats each PostgreSQL database as one session (drawing + rules + libraries + users): list (per database size, shape/connector/page/user counts and last change; one connection per database), create [--sample], migrate, backup (pg_dump -Fc --no-owner to backups/<name>-<time>.dump), restore (optionally --replace: DROP DATABASE WITH (FORCE), then pg_restore and apply_migrations to upgrade old backups), copy (CREATE DATABASE ... TEMPLATE, fails if the source is in use) and drop (typed confirmation unless --yes). Database names are validated by regex before being interpolated into DDL. pg_dump/pg_restore run inside the visio_graph_db Docker container when it is running, else from PATH (or --local), with PGPASSWORD passed via the environment. manage_users wraps auth.list_users/create_user/set_password/set_disabled; passwords come from a hidden prompt or VISIO_PASSWORD, never argv. Both default to the hard-coded development credentials when DATABASE_URL is unset.

**Key elements**

- `db_tool commands` (function): cmd_list/create/migrate/backup/restore/copy/drop dispatched from main via a dict; ToolError for user-facing failures.
- `apply_migrations / schema_sql` (function): Runs every NNN_*.sql in order; strips 001's seed for existing databases or without --sample.
- `tool_command / docker_available` (function): Runs pg_dump/pg_restore via docker exec in visio_graph_db if running, else local binaries with host/port from DATABASE_URL.
- `manage_users run / main` (function): list/add/passwd/disable/enable using auth functions with a small pool (max 2).

## Part: Performance tooling

generate_network.py (235 lines) builds a deterministic (seeded) hierarchical network: Internet, 2 firewalls, 2 core routers, then N site containers each with 2 distribution switches, about sqrt(n) access switches and endpoints in a grid, with realistic Shape Data; default 3000 nodes / 20 sites into a separate database visio_graph_perf (refuses the development DB without --force). It truncates and bulk-loads with executemany in one transaction (containers first for FKs) and runs ANALYZE. perf_data/visio_graph_perf_3000.dump is a stored backup of such a database. perf_check.py drives a running server as real WebSocket clients and reports median/p95/max for: connect -> INIT_GRAPH (single and N simultaneous), LOCK of the best-connected node plus its edges, UNLOCK notification to a second user, a 50 ms-throttled drag of UPDATEs (echo and broadcast latency), and LOCK of a whole site container. No measured results are stored in the repository, so actual figures are not known from this analysis.

**Key elements**

- `Builder / build` (class): Accumulates object and edge tuples with generated Shape Data and sequential 10.x.y.z IPs; build() lays out core and sites.
- `generate_network main` (function): Creates the target DB, applies 001 (no seed)/002/003, truncates and bulk inserts in one transaction, ANALYZE, prints counts and timing.
- `perf_check main` (function): Measurement scenarios with median/p95/max summaries; uses its own Client with a timestamped inbox.
- `perf_check Client` (class): WebSocket client with reader task recording perf_counter arrival times.

## Part: Automated test suite

tests/ (59 tests in 9 files, pytest-asyncio auto mode). conftest provisions <db>_test (or TEST_DATABASE_URL), drops and recreates all tables from the migrations once per session, truncates and reseeds the sample graph before each test, resets login_throttle, and skips everything cleanly if PostgreSQL is unreachable. live_server runs the real app (lifespan, pool, sweeper) under uvicorn on a free port; the sweep_interval marker patches SWEEP_INTERVAL_SECONDS before startup. stub_server disables lifespan and monkeypatches snapshot/session/library functions to test WebSocket plumbing and validation without a database. Coverage highlights: lock races, opposite-order multi-locks and many overlapping lock orders without deadlock, LOCK_REQUIRED/CONFLICT paths, cascade deletes, TTL sweeper, disconnect release, auth flows and throttling, one-client-per-user and reconnect replacement, library/shared catalog privacy, rules and pages broadcast, all-or-nothing batches, and a 3999-object CREATE_BATCH in one transaction. There is no test for an UPDATE_BATCH larger than the outbound queue.

**Key elements**

- `LiveServer / run_uvicorn` (class): Starts uvicorn on a free port in-process; token_for signs up or logs in; connect waits for INIT_GRAPH.
- `WSClient` (class): Buffers events with wait_for(event, predicate, timeout).
- `database_url / db / live_server / stub_server` (function): Provisioning, per-test reset, real-server and stub-server fixtures (stub monkeypatches snapshot, session lookup and library).
- `test_concurrency.py` (module): 15 tests: lock races, opposite/overlapping lock orders without deadlock, update/delete lock rules, version conflict, cascades, unlock, disconnect, sweeper, expi...

## Pattern: Pessimistic locking with expiring leases

Application-level leases in graph_objects.locked_by/lock_expires_at, granted all-or-nothing by handle_lock for a whole closure, required by UPDATE/UPDATE_BATCH/DELETE (_held_by), refreshed by every UPDATE (TTL 30 s), released by UNLOCK, on the user's last disconnect, and by the TTL sweeper (FOR UPDATE SKIP LOCKED). Expiry is evaluated with clock_timestamp() everywhere, so an expired lease can be taken over before the sweeper runs (tested). Leases are per user_id, not per connection.

**Participants:** `handle_lock`, `handle_update`, `handle_update_batch`, `handle_delete`, `release_locks / handle_unlock`, `sweep_expired_locks / _sweeper_loop`, `graph_objects`

## Pattern: Deadlock avoidance by global lock ordering

Every multi-row row lock (FOR UPDATE / FOR KEY SHARE) is taken over a list sorted by sorted_ids (canonical lowercase UUID strings, same order as PostgreSQL uuid) with ORDER BY id (CLAUDE.md rule 1). CREATE takes the FK KEY SHARE locks itself in sorted order so the implicit FK checks cannot deadlock with a sorted DELETE. Library: categories before items, sorted. Pages: all page rows in id order for delete. A lock_timeout of 5 s turns pathological waits into BUSY; DeadlockDetectedError is still caught and reported.

**Participants:** `sorted_ids`, `DESCENDANTS_SQL / DELETE_CLOSURE_SQL / LOCK_ROWS_SQL`, `handle_lock`, `handle_create`, `handle_create_batch`, `handle_delete`, `handle_update_batch`, `upsert_category / delete_category / upsert_item / delete_item`, `delete_page`, `release_locks / handle_unlock`

## Pattern: Optimistic concurrency with version counters

Each graph object, library category/item, rule and page carries a version incremented on every write. Writers may send expected_version; a mismatch is rejected (CONFLICT event with current state for graph UPDATE, ERROR CONFLICT plus full resync for library/rules/pages). For rules and pages expected_version 0 means 'must not exist yet'. This is what makes per-user undo safe (CLAUDE.md rule 3), combined with the lease.

**Participants:** `handle_update`, `handle_update_batch`, `upsert_category / delete_category / upsert_item / delete_item`, `load_rules / upsert_rule / delete_rule`, `load_pages / upsert_page`, `delete_page`, `graph_objects`

## Pattern: Typed message dispatch (discriminated union + handler table)

ClientMessage is a Pydantic discriminated union on 'action'; dispatch() validates once and calls HANDLERS[msg.action](pool, mgr, client, msg). Every handler has the same signature, making the protocol a command table. Uniform error envelopes come from error_event().

**Participants:** `ClientMessage union and adapter`, `HANDLERS`, `dispatch`, `_Msg`, `error_event / dumps`

## Pattern: Publish-subscribe broadcast after commit

Handlers commit first and then publish events (OBJECT_CREATED/UPDATED/DELETED/LOCKED/UNLOCKED, LIBRARY, RULES, PAGES) through ConnectionManager to all, to one user's connections, or to one client. Events are serialized once per broadcast. Clients are expected to apply events idempotently by version.

**Participants:** `ConnectionManager`, `handle_update`, `handle_create_batch`, `_library_op / _rules_op / _pages_op`, `sweep_expired_locks / _sweeper_loop`

## Pattern: Single-writer outbound queue per connection

Client.queue (bounded 5000) with one writer task per WebSocket; producers call the non-blocking enqueue(). Guarantees ordered, non-interleaved sends and isolates slow consumers (dropped with 1013 when full) from the rest of the room.

**Participants:** `Client`, `ConnectionManager`

## Pattern: Snapshot then incremental events

On connect the client is registered first, then receives INIT_GRAPH (objects, edges, pages from one consistent read) and LIBRARY; after that only deltas. Events queued during the snapshot are delivered afterwards and must be ignored if their version is not newer. Catalog data (library, rules, pages) instead uses full-state resync after every change.

**Participants:** `ws_endpoint`, `load_snapshot`, `ConnectionManager`

## Pattern: Mutate then push full state (catalog sync)

_library_op, _rules_op and _pages_op share one template: run the domain mutation, map its typed exception to an ERROR (and resync the requester with the full list on CONFLICT/NOT_FOUND), otherwise load the full list and send it to the audience, the requester's copy carrying req_id. Simple and robust for small collections; cost grows with collection size (each change reloads and resends all rules/pages/the whole library).

**Participants:** `_library_op / _rules_op / _pages_op`, `load_library`, `load_rules / upsert_rule / delete_rule`, `load_pages / upsert_page`

## Pattern: Closure-based cascade locking

LOCK and DELETE operate on the transitive closure of the requested ids (recursive CTE over parent_id; DELETE also adds every attached edge), lock it, recompute it while holding the locks, and retry up to 3 times if it changed. This keeps container moves and cascading deletes consistent under concurrent attaches.

**Participants:** `DESCENDANTS_SQL / DELETE_CLOSURE_SQL / LOCK_ROWS_SQL`, `handle_lock`, `handle_delete`, `release_locks / handle_unlock`

## Pattern: Idempotent self-applied migrations

Each domain module owns its SQL file (MIGRATION_FILE) and an ensure_schema() executed at startup; all statements are IF NOT EXISTS style. db_tool.apply_migrations runs all files in order. No version table.

**Participants:** `lifespan`, `apply_migrations / schema_sql`, `graph_objects`, `stencil_categories / stencil_items / stencil_library_seeded`, `users / user_sessions`, `validation_rules / validation_rules_seeded`, `pages`, `007 edge indexes`

## Pattern: Typed domain errors mapped to protocol errors

AuthError, LibraryError, RuleError, PageError (code, message, ids) are raised by the pure persistence modules and translated in server.py to HTTP statuses (AUTH_STATUS) or ERROR events. Keeps domain modules free of transport concerns (a light layered architecture: transport in server.py, persistence/domain logic in modules).

**Participants:** `AuthError`, `LibraryError`, `RuleError`, `PageError`, `_library_op / _rules_op / _pages_op`, `register / login / logout`

## Workflow: Login and connect handshake

POST /auth/login -> throttle -> authenticate (scrypt in thread) -> connected_elsewhere -> create_session -> token. Then WS /ws/{user}: accept -> session_user -> one-client check / stale kick -> register -> load_snapshot -> INIT_GRAPH -> library seed -> LIBRARY -> start writer -> receive loop.

**Login and connect handshake**

```mermaid
sequenceDiagram
  participant C as Client app
  participant G as Gateway
  participant A as auth
  participant M as ConnectionManager
  participant DB as PostgreSQL
  C->>G: POST /auth/login
  G->>A: throttle + authenticate (scrypt in thread)
  A->>DB: users lookup
  G->>G: connected_elsewhere?
  G->>A: create_session
  G-->>C: token
  C->>G: WS /ws/{user} Bearer token
  G->>A: session_user(token)
  G->>M: kick stale, register(client)
  G->>DB: load_snapshot (repeatable read)
  G-->>C: INIT_GRAPH
  G-->>C: LIBRARY
  G->>G: start writer, receive loop
```

## Workflow: Lock, edit, unlock

LOCK (closure lease) -> LOCK_ACK/OBJECT_LOCKED -> UPDATE every 50 ms during drags (lease check, version, merge, broadcast) -> UNLOCK -> OBJECT_UNLOCKED. Undo sends UPDATE with expected_version after re-locking.

**Lock, drag, unlock**

```mermaid
sequenceDiagram
  participant A as User A
  participant S as Server
  participant DB as PostgreSQL
  participant B as User B
  A->>S: LOCK ids
  S->>DB: closure CTE, sorted FOR UPDATE, set lease
  S-->>A: LOCK_ACK (closure)
  S-->>B: OBJECT_LOCKED
  loop every 50 ms while dragging
    A->>S: UPDATE id, properties
    S->>DB: FOR UPDATE, lease + version check, merge, version+1
    S-->>A: OBJECT_UPDATED (echo)
    S-->>B: OBJECT_UPDATED
  end
  A->>S: UNLOCK ids
  S->>DB: clear own leases
  S-->>B: OBJECT_UNLOCKED
```

## Workflow: Cascade delete

DELETE ids -> delete closure (descendants + edges) -> sorted FOR UPDATE -> recompute/retry -> lease check on all -> DELETE with FK cascade -> OBJECT_DELETED.

**Cascade delete with closure retry**

```mermaid
flowchart TD
  start[DELETE ids] --> cl[Compute closure: descendants + attached edges]
  cl --> miss{all requested exist?}
  miss -- no --> nf[ERROR NOT_FOUND]
  miss -- yes --> lock[Lock closure rows in sorted order]
  lock --> re{closure unchanged?}
  re -- no, retry up to 3 --> cl
  re -- no, retries used --> busy[ERROR BUSY]
  lock -- lock_timeout --> busy
  re -- yes --> held{caller holds lease on all?}
  held -- no --> lr[ERROR LOCK_REQUIRED]
  held -- yes --> del[DELETE rows, FK cascade]
  del --> ev[Broadcast OBJECT_DELETED]
```

## Workflow: Batch create and update

CREATE_BATCH: in-memory checks -> KEY SHARE outside refs -> two unnest INSERTs -> one OBJECTS_CREATED. UPDATE_BATCH: sorted FOR UPDATE -> checks -> one unnest UPDATE -> N OBJECT_UPDATED + UPDATE_BATCH_ACK.

**Batch create**

```mermaid
flowchart TD
  m[CREATE_BATCH items] --> dup{duplicate ids?}
  dup -- yes --> e1[ERROR INVALID_MESSAGE]
  dup -- no --> cyc{parent cycle in batch?}
  cyc -- yes --> e2[ERROR INVALID_REFERENCE]
  cyc -- no --> ks[KEY SHARE outside refs, sorted]
  ks --> chk{refs exist, parents are containers, ends not edges, ids free?}
  chk -- no --> e3[ERROR with offending ids]
  chk -- yes --> ins[INSERT objects via unnest, INSERT edges via unnest]
  ins --> ev[One OBJECTS_CREATED to everyone]
```

## Workflow: Catalog mutation and resync

Library/rule/page upsert or delete -> domain function in its own transaction -> on error ERROR (+ full resync on CONFLICT) -> else full list to audience and requester (with req_id).

**Catalog mutation and resync**

```mermaid
sequenceDiagram
  participant U as Requester
  participant S as _rules_op / _pages_op / _library_op
  participant D as Domain module
  participant O as Others
  U->>S: RULE_UPSERT (expected_version)
  S->>D: upsert_rule
  alt version mismatch
    D-->>S: RuleError CONFLICT
    S-->>U: ERROR CONFLICT
    S-->>U: RULES (full list, resync)
  else ok
    S->>D: load_rules
    S-->>O: RULES (full list)
    S-->>U: RULES with req_id
  end
```

## Workflow: Lease expiry and disconnect cleanup

Disconnect of a user's last connection -> release_locks(all) -> OBJECT_UNLOCKED. Independently, sweeper every 5 s -> SKIP LOCKED select of expired leases -> clear -> OBJECT_UNLOCKED.

**Lease expiry and disconnect cleanup**

```mermaid
flowchart TD
  disc[WebSocket closed] --> last{last connection of the user?}
  last -- yes --> rel[release_locks all of user]
  last -- no --> keep[keep leases]
  rel --> ev1[Broadcast OBJECT_UNLOCKED]
  tick[Sweeper every 5 s] --> sel[Select expired leases FOR UPDATE SKIP LOCKED]
  sel --> any{any?}
  any -- yes --> clr[Clear leases] --> ev2[Broadcast OBJECT_UNLOCKED]
  any -- no --> tick
```

## Scenario: A new team member signs up and opens the drawing

The client calls POST /auth/register (if sign-up is enabled), receives a token, connects, and gets INIT_GRAPH (all objects, edges, pages) and a seeded personal LIBRARY. If the name was used before accounts existed, the user inherits that name's library and leases.

## Scenario: Moving a device while colleagues watch

LOCK on the node (the client includes attached edges if it will reroute them), UPDATE x/y every 50 ms (each broadcast to everyone, lease refreshed), UNLOCK on drop. Colleagues see OBJECT_LOCKED, the movement, then OBJECT_UNLOCKED. perf_check measures exactly this.

## Scenario: Two people grab the same shape

Both send LOCK; row locks serialize them; the second gets LOCK_ACK success=false reason LOCKED with the holder's name. Overlapping multi-object locks in different orders cannot deadlock because of sorted locking (tested with many overlapping orders).

## Scenario: Undo after a colleague changed the shape

User A moved a node (version 5); user B later edited it (version 6). A's undo re-locks and sends UPDATE with expected_version 5; the server answers CONFLICT with the current version and properties, and nothing is overwritten.

## Scenario: Deleting a whole site container

LOCK on the container returns the whole descendant closure; DELETE requires leases on the closure plus all attached edges (including cables to devices outside the site, which may be locked by someone else, giving LOCK_REQUIRED). On success all rows disappear via FK cascade and one OBJECT_DELETED lists them all.

## Scenario: Pasting or importing thousands of objects, then undoing

The client sends one CREATE_BATCH (up to 20000 items, all or nothing, one OBJECTS_CREATED). Undo locks and DELETEs the same ids (fast since migration 007). A Re-Layout or bulk edit uses UPDATE_BATCH; above about 5000 objects its per-object broadcasts can overflow the client queues (see part.realtime).

## Scenario: A laptop crashes mid-edit

The WebSocket closes: if it was the user's last connection, all their leases are released immediately. If the network silently dies, leases expire after 30 s without UPDATEs and the sweeper (every 5 s) frees them. Reconnecting with the same session replaces the stale connection (close 4000); another session of the same user is refused (4409).

## Scenario: Team lead adjusts the validation rules

RULES_GET seeds 12 defaults once; RULE_UPSERT/RULE_DELETE with expected_version; every client receives the full RULES list and re-evaluates its Problems pane locally.

## Scenario: Curating the team's shared Shapes catalog

Messages with scope 'shared' operate on SHARED_OWNER rows; every connection receives the updated catalog; personal changes go only to the user's own connections.

## Scenario: Organizing the drawing into pages and layers

PAGE_UPSERT changes names, order, layers and Data Graphics; to remove a page the client first deletes its objects, then PAGE_DELETE (NOT_EMPTY / LAST_PAGE guards).

## Scenario: Administrator runs several project sessions and backups

db_tool create project_x, dbserver_start.bat project_x 8001 for a second server, db_tool backup / restore --replace (stop the server first), manage_users add/disable. Disabling a user ends their sessions but does not close an already open WebSocket.

## UX example: Dragging a device while a colleague watches

What the user sees and does, as stored in the analysis:

LOCK on the node (the client includes attached edges if it will reroute them), UPDATE x/y every 50 ms (each broadcast to everyone, lease refreshed), UNLOCK on drop. Colleagues see OBJECT_LOCKED, the movement, then OBJECT_UNLOCKED. perf_check measures exactly this.

## UX example: Two users reaching for the same device

What the user sees and does, as stored in the analysis:

Both send LOCK; row locks serialize them; the second gets LOCK_ACK success=false reason LOCKED with the holder's name. Overlapping multi-object locks in different orders cannot deadlock because of sorted locking (tested with many overlapping orders).

## UX example: Undo after a colleague edited the same object

What the user sees and does, as stored in the analysis:

User A moved a node (version 5); user B later edited it (version 6). A's undo re-locks and sends UPDATE with expected_version 5; the server answers CONFLICT with the current version and properties, and nothing is overwritten.

## UX example: Pasting or importing a large block

What the user sees and does, as stored in the analysis:

The client sends one CREATE_BATCH (up to 20000 items, all or nothing, one OBJECTS_CREATED). Undo locks and DELETEs the same ids (fast since migration 007). A Re-Layout or bulk edit uses UPDATE_BATCH; above about 5000 objects its per-object broadcasts can overflow the client queues (see part.realtime).

## UX example: A client crashes or loses its network

What the user sees and does, as stored in the analysis:

The WebSocket closes: if it was the user's last connection, all their leases are released immediately. If the network silently dies, leases expire after 30 s without UPDATEs and the sweeper (every 5 s) frees them. Reconnecting with the same session replaces the stale connection (close 4000); another session of the same user is refused (4409).

## Performance and known limits

generate_network.py (235 lines) builds a deterministic (seeded) hierarchical network: Internet, 2 firewalls, 2 core routers, then N site containers each with 2 distribution switches, about sqrt(n) access switches and endpoints in a grid, with realistic Shape Data; default 3000 nodes / 20 sites into a separate database visio_graph_perf (refuses the development DB without --force). It truncates and bulk-loads with executemany in one transaction (containers first for FKs) and runs ANALYZE. perf_data/visio_graph_perf_3000.dump is a stored backup of such a database. perf_check.py drives a running server as real WebSocket clients and reports median/p95/max for: connect -> INIT_GRAPH (single and N simultaneous), LOCK of the best-connected node plus its edges, UNLOCK notification to a second user, a 50 ms-throttled drag of UPDATEs (echo and broadcast latency), and LOCK of a whole site container. No measured results are stored in the repository, so actual figures are not known from this analysis.

**Known risks from the analysis summary**

- UPDATE_BATCH broadcasts one event per object; above about 5000 objects this can overflow the 5000-entry client queues and drop all clients.
- INIT_GRAPH sends the whole graph on connect.
- delete_page's NOT_EMPTY check scans graph_objects.
- Room and login throttle state are in-process only (no horizontal scaling).
- Disabling a user does not close their open WebSocket.
- No measured performance results are stored, so actual figures are unknown.

## Detail: dispatch

Parse JSON -> INVALID_JSON; validate -> INVALID_MESSAGE; call handler; DeadlockDetectedError -> DEADLOCK (logged as error); other exceptions -> INTERNAL_ERROR (logged with traceback). Extracts action/req_id defensively from the raw dict for error replies.

Code: [server.py:1056-1083](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:1056)

## Detail: HANDLERS

dict action -> handler coroutine, 18 entries; all handlers share the signature (pool, mgr, client, msg).

Code: [server.py:1034-1053](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:1034)

## Detail: ClientMessage union and adapter

Annotated Union of 18 message models with Field(discriminator='action'); client_message_adapter is a module-level TypeAdapter built once (validation cost is paid per message only).

Code: [server.py:218-224](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:218)

## Detail: CreateItem

Fields of one CREATE: id, object_type NODE|CONTAINER|EDGE, parent_id, properties, edge-only source/target node ids and ports (default EAST/WEST). After-validator: EDGE needs both ends and cannot reference itself; non-EDGE cannot have ends; no self parent.

Code: [server.py:76-100](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:76)

## Detail: UpdateBatchMsg

UPDATE_BATCH (v1.9): 1..20000 UpdateItems (id, properties, expected_version), all or nothing.

Code: [server.py:129-134](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:129)

## Detail: sorted_ids

Returns sorted set of canonical lowercase UUID strings; raises on invalid input. Lexicographic order equals PostgreSQL uuid byte order (tested in test_protocol.py). Central to deadlock avoidance.

Code: [server.py:243-248](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:243)

## Detail: Client

Per-WebSocket state: user_id, session (token hash), bounded queue (5000), writer task, closed flag. enqueue() non-blocking; on QueueFull logs, marks closed and schedules close 1013. kick() closes with a given code (4000 on replacement). _writer_loop stops on None sentinel or any send error. stop() cancels the writer.

Code: [server.py:273-323](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:273)

## Detail: ConnectionManager

Single room: set of Clients; register/unregister; user_connected and user_clients are O(clients) scans; unicast, send_to_user (exclude), broadcast (exclude). Serializes each payload once per call. Iterates over a list copy so concurrent unregister is safe.

Code: [server.py:326-357](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:326)

## Detail: load_snapshot

REPEATABLE READ read-only transaction reading all graph_objects (ORDER BY id) and graph_edges, plus pages via the pool. Payload size is O(whole graph) and is sent as one WebSocket frame; this is the dominant cost of connecting to a large drawing (perf_check measures it).

Code: [server.py:413-429](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:413)

## Detail: DESCENDANTS_SQL / DELETE_CLOSURE_SQL / LOCK_ROWS_SQL

Recursive CTEs over parent_id (uses idx_graph_objects_parent_id); delete closure adds edges by source/target (uses the 007 edge indexes); LOCK_ROWS_SQL locks rows ORDER BY id FOR UPDATE and computes lock_active with clock_timestamp().

Code: [server.py:432-460](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:432)

## Detail: handle_lock

Closure compute -> sorted FOR UPDATE -> recompute (retry on change, max 3) -> all-or-nothing lease for the whole closure. Failures: NOT_FOUND, LOCKED (with holder), BUSY (lock_timeout or repeated changes). Re-locking own objects is allowed and refreshes the TTL. Success: LOCK_ACK to requester with the closure ids, OBJECT_LOCKED to others.

Code: [server.py:480-529](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:480)

## Detail: handle_update

Single-row FOR UPDATE; NOT_FOUND / LOCK_REQUIRED / CONFLICT (with current_version and current_properties); properties || patch (shallow merge: nested keys such as 'data' are replaced as a whole), version+1, lease refreshed. Broadcast OBJECT_UPDATED to all including the sender (the echo is the ack). This is the hot path during drags (client throttles to one per 50 ms).

Code: [server.py:532-570](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:532)

## Detail: handle_update_batch

Duplicates rejected; one SELECT ... ORDER BY id FOR UPDATE over sorted ids; checks NOT_FOUND, LOCK_REQUIRED, CONFLICT for the whole batch; one UPDATE FROM unnest(ids, patches). Then one OBJECT_UPDATED broadcast per object plus UPDATE_BATCH_ACK {versions}. Performance issue: N objects x C clients messages, enqueued synchronously; for N > 5000 this exceeds OUTBOUND_QUEUE_MAX and drops every connected client.

Code: [server.py:573-627](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:573)

## Detail: handle_create

Sorted FOR KEY SHARE on referenced ids (parent, ends), type checks (parent must be CONTAINER, ends must not be EDGE), INSERT object (+ graph_edges row for EDGE); UniqueViolation -> ALREADY_EXISTS, ForeignKeyViolation -> INVALID_REFERENCE. Broadcast OBJECT_CREATED.

Code: [server.py:727-788](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:727)

## Detail: handle_create_batch

In-memory checks first (duplicates, parent cycles within the batch), then KEY SHARE on outside references in sorted order, type checks, ALREADY_EXISTS check, and two set-based INSERT ... SELECT FROM unnest() statements (FKs checked at statement end, so intra-batch references work in any order). One OBJECTS_CREATED broadcast. Tested with 3999 objects in one transaction.

Code: [server.py:630-724](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:630)

## Detail: handle_delete

Closure = descendants + attached edges; sorted FOR UPDATE; recompute and retry; requires the caller's lease on every row (LOCK_REQUIRED lists those not held); DELETE relies on ON DELETE CASCADE for graph_edges. Broadcast OBJECT_DELETED with the closure.

Code: [server.py:791-829](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:791)

## Detail: release_locks / handle_unlock

Releases only leases held by the user: all of them (disconnect) or the descendant closure of the given ids; rows locked in sorted order before UPDATE. handle_unlock broadcasts OBJECT_UNLOCKED when anything was released.

Code: [server.py:832-866](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:832)

## Detail: sweep_expired_locks / _sweeper_loop

Every SWEEP_INTERVAL_SECONDS (5 s): clears leases with lock_expires_at <= clock_timestamp() using ORDER BY id FOR UPDATE SKIP LOCKED (never blocks behind handlers; skipped rows are retried next time), uses the partial lock-expiry index, broadcasts OBJECT_UNLOCKED. Exceptions are logged and the loop continues.

Code: [server.py:869-898](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:869)

## Detail: lifespan

Creates pool, runs ensure_schema of library, auth, rules, pages and the 007 edge-index SQL, creates ConnectionManager, starts the lock-sweeper task; cleans up on shutdown.

Code: [server.py:1090-1109](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:1090)

## Detail: ws_endpoint

Handshake and receive loop described in the part. Binary frames are decoded as UTF-8 with replacement. Locks are released only when the user's last connection is gone.

Code: [server.py:1204-1269](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:1204)

## Detail: register / login / logout

Credentials model (extra forbid, max lengths), AUTH_STATUS code->HTTP status, module-level login_throttle. login: throttle check, authenticate, record success/failure, then ALREADY_CONNECTED via connected_elsewhere unless the caller presents the token of the currently connected session. register honours VISIO_ALLOW_SIGNUP. All return {user_id, token, expires_at}.

Code: [server.py:1125-1201](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:1125)

## Detail: connected_elsewhere

True if the user has a connection whose login session hash differs; implements one client per user. Called without an await before register() in ws_endpoint, so check and register are atomic on the event loop.

Code: [server.py:1169-1171](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:1169)

## Detail: _library_op / _rules_op / _pages_op

Template helpers plus the 11 catalog handlers. library_owner maps scope shared to SHARED_OWNER. Library: personal changes go to the user's other connections, shared changes to everyone; LIBRARY_GET seeds the personal library. Rules: RULES_GET seeds defaults. Each mutation reloads and resends the full collection.

Code: [server.py:905-1031](vscode://file/D:/proj/NetTeamSessionMgr/backend/server.py:905)

## Detail: AuthError

Exception with code and message (INVALID_USER_ID, WEAK_PASSWORD, USER_EXISTS, INVALID_CREDENTIALS, ACCOUNT_DISABLED, NO_SUCH_USER).

Code: [auth.py:46-52](vscode://file/D:/proj/NetTeamSessionMgr/backend/auth.py:46)

## Detail: LoginThrottle

Per case-folded name deque of failure timestamps (monotonic); blocked() at >= 5 within 300 s; succeeded() clears. In-memory, per process, keys never evicted.

Code: [auth.py:200-225](vscode://file/D:/proj/NetTeamSessionMgr/backend/auth.py:200)

## Detail: authenticate

Constant-shape verification using _DUMMY_HASH for unknown users; same message for both failure kinds; disabled check after the password.

Code: [auth.py:154-165](vscode://file/D:/proj/NetTeamSessionMgr/backend/auth.py:154)

## Detail: delete_page

Locks all page rows in id order, checks version, LAST_PAGE, then NOT_EMPTY via an unindexed JSONB expression count over graph_objects (full scan).

Code: [pages.py:141-158](vscode://file/D:/proj/NetTeamSessionMgr/backend/pages.py:141)

## Detail: LiveServer / run_uvicorn

Starts uvicorn on a free port in-process; token_for signs up or logs in; connect waits for INIT_GRAPH.

Code: [tests/conftest.py:183-251](vscode://file/D:/proj/NetTeamSessionMgr/backend/tests/conftest.py:183)

## Detail: test_concurrency.py

15 tests: lock races, opposite/overlapping lock orders without deadlock, update/delete lock rules, version conflict, cascades, unlock, disconnect, sweeper, expired lock takeover, create references.

Code: [tests/test_concurrency.py:1-313](vscode://file/D:/proj/NetTeamSessionMgr/backend/tests/test_concurrency.py:1)

## Summary

Together the parts achieve the goal: the gateway authenticates and holds the socket, the protocol layer turns raw JSON into typed commands, the graph engine applies them in PostgreSQL under expiring leases, ordered row locks and version checks, and the realtime room broadcasts committed changes through per-connection writer queues. Domain modules keep the stencil library, rules and pages consistent, while the schema, admin tools, load generator and real-server tests keep it operable. The main design risks are single-process state and fan-out cost for large batches and the initial snapshot.
