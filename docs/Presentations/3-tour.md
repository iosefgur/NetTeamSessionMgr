# Network Designer backend: a design tour

_Level: tour · Analysis 3 of `D:/proj/NetTeamSessionMgr/backend` · Generated 2026-11-22T13:58:50+00:00_

## What the backend is for

Network Designer is a Visio-like tool in which a team edits one network drawing together from Qt desktop clients. The backend keeps every client's view identical and prevents people from overwriting each other.

Design in one paragraph: HTTP handles accounts; one WebSocket per client carries every editing message. Each message is validated by a Pydantic discriminated union, routed through a dispatch table to a handler that runs **one database transaction**, and the result is broadcast to all connected clients through per-connection outbound queues. State lives in PostgreSQL; the server is a thin, strongly validated real-time hub.

## Overview: the parts and how they connect

- **Gateway** wires FastAPI, the pool, the room and the sweeper, and runs the WebSocket handshake.
- **Protocol** validates and dispatches messages to handlers.
- **Graph engine** holds the editing rules (leases, versions, cascades, batches). It is the core.
- **Realtime** delivers events to clients.
- **Auth, Library, Rules, Pages** are small persistence modules with typed errors.
- **Schema** (idempotent SQL migrations) is shared by all; **Admin**, **Perf** and **Tests** build on the server's own modules.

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

## Gateway and app wiring

Entry point. `lifespan` creates the pool, the connection room and the background lease sweeper. `ws_endpoint` runs the session: authenticate the bearer session, enforce one client per user (a newer connection replaces the older one with close code 4000), register, send the snapshot and seed the default library, then loop over incoming messages calling `dispatch`. On exit it releases the user's leases. Account endpoints (register, login, logout) use the auth module and a per-name login throttle.

## Protocol messages and dispatch

Each action is a small Pydantic class derived from a base that carries `req_id`. The `ClientMessage` union selects the class by the `action` field, and the `HANDLERS` dictionary maps actions to handler coroutines. Adding an action means a model, a handler and a table entry. Errors always return in one ERROR shape carrying the caller's `req_id`.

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

## Graph editing and locking engine

The core. Every change is one transaction. Handlers cover lock, update, batch update, create, batch create, delete and release, plus the background sweeper. Multi-row locks are taken in sorted id order, edits need the caller's lease, undo-style edits carry the expected version, and container operations automatically include their contents. Batch variants make paste, import and re-layout all-or-nothing.

## Connection room and broadcasting

`Client` owns a bounded outbound queue and a single writer task; `ConnectionManager` is the set of clients with three delivery modes: one connection, all connections of a user, or everyone (optionally except the sender). Handlers only enqueue messages and never wait on a slow socket.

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

## Shared catalogs: library, rules and pages

Three small modules with pure database logic and typed errors (`LibraryError`, `RuleError`, `PageError`). The server wraps each mutation, then pushes the **complete** list to the right audience. Library: nested categories and items in two scopes with ownership checks. Rules: a team-wide versioned list that clients interpret. Pages: versioned page/layer definitions, also embedded in the initial snapshot.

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

## Accounts and login sessions

A self-contained module: validate, hash passwords, authenticate, create/look up/delete bearer sessions, and a per-name failed-login brake (`LoginThrottle`). Used by the HTTP endpoints, the WebSocket handshake and the admin CLI.

## Database schema and migrations

Plain SQL migrations define graph objects and edges, stencil categories/items, users/sessions, rules and pages. JSONB holds flexible geometry and data. Migrations are safe to rerun and applied at startup; a later migration adds edge indexes that make cascade lookups cheap.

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

## Admin, performance and test tooling

- **Admin**: command-line tools for session databases and user accounts, reusing server modules and migrations.
- **Performance**: a seeded generator (default 3000 nodes, 20 sites, in a separate database) and a latency probe that drives real WebSocket clients.
- **Tests**: integration-first, using the real server, real database and real WebSocket clients, with a database-free stub for protocol-only checks.

## Pessimistic leases that expire

Object-level check-out: one user edits an object at a time. The lease has a time limit, so it frees itself if a client vanishes. Participants: lock, update, delete and release handlers, the sweeper, and the object table.

## Global lock ordering against deadlocks

Every handler locks rows in the same sorted id order (`sorted_ids`, `ORDER BY id`), so no two transactions can wait on each other in a circle.

## Optimistic version checks

Every change names the version it is based on. If someone got there first, the change is refused with CONFLICT and the client learns the current state. This makes per-user undo safe, and is used across graph, library, rules and pages.

## Closure locking for containers

Locking or deleting a container automatically covers everything inside it and the connectors touching it. The set is computed and re-verified inside the transaction, with retry if it changed.

## Typed command dispatch

A switch board: validation in front, a handler table behind, one uniform error envelope.

## Broadcast after commit

The room publishes state changes; every connected client receives them simply by being connected.

## Single-writer outbound queue

Many producers, one consumer per socket. A full queue (5000 entries) closes that client with code 1013 instead of stalling everybody.

## Snapshot, then deltas

A new client gets the whole graph, then a stream of events. Versions make replayed events harmless.

## Mutate, then resend the full list

For small shared lists the server resends the whole list after each change, so clients cannot drift. On CONFLICT or NOT_FOUND the requester is resynced.

## Typed domain errors

Domain modules raise errors with a machine code; the transport layer maps them to protocol ERROR events.

## Idempotent self-applied migrations

Schema upgrades can be rerun safely and run automatically on startup.

## Workflow: login and connect

A client registers or logs in over HTTP, opens the WebSocket with its session token, and the gateway authenticates, replaces any older connection of that user, registers the client, and sends the snapshot (graph, pages) plus the shared library.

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

## Workflow: lock, edit, unlock

The client leases an object (and its contents), sends throttled updates carrying the expected version, then releases it. Each step commits in a transaction and is broadcast to the other clients.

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

## Workflow: cascade delete

Deleting a container computes the closure of contents and connectors, locks it in sorted order, verifies it, and deletes everything in one transaction. If the closure changed meanwhile, the operation retries.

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

## Workflow: batch create and update

Paste, import, re-layout and their undo are single messages. The batch is validated as a whole and applied all-or-nothing with set-based SQL.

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

## Workflow: catalog mutation and resync

Library, rule and page changes are written, then the full list is pushed to the right audience.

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

## Workflow: lease expiry and disconnect cleanup

When a connection ends, its leases are released. A sweeper also returns expired leases every 5 seconds without ever blocking behind active handlers.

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

## User scenarios

- **First login**: a new member signs up, connects, and receives the whole drawing and a default Shapes library.
- **Moving a device**: lease, throttled drag updates seen live by colleagues, release.
- **Two people grab the same shape**: leases are all-or-nothing; the loser is told who holds it.
- **Undo after a colleague's change**: the version check refuses a stale undo and returns the current state.
- **Deleting a site**: the container and everything in it go together.
- **Paste or import thousands of objects**, then undo, as single steps.
- **A laptop crashes mid-edit**: cleanup and the sweeper free the leases; reconnecting works.
- **Team rules, shared library, pages**: edited by one person, shown identically to all.
- **Administrator** runs several project sessions and backups.

## What the user sees and does

**Dragging a device.** Alice grabs a router. The client sends a LOCK; other users see it marked as held by Alice. As she drags, updates (throttled to about 50 ms) appear on Bob's screen. On drop the client releases the lock and the shape becomes editable by anyone.

**Collision.** Bob tries to select the same router. His lock request fails as a whole, with a message naming the current holder.

**Stale undo.** Alice presses undo after Bob changed the shape. The undo carries the old version, so the server refuses it and sends the current state rather than overwriting Bob's work.

**Laptop crash.** Alice's connection drops. Her leases are released, at once or after the timeout, and her shapes become editable by the team.

## Performance characteristics

Designed for thousands of shapes and many simultaneous clients.

- Batch operations use one set-based SQL statement and one transaction; edge indexes keep cascades cheap; the sweeper uses SKIP LOCKED so it never blocks.
- Bounded 5000-entry queues protect the server from slow clients.
- **Risks**: UPDATE_BATCH broadcasts one event per object, so more than about 5000 objects can overflow client queues and drop every client; the initial snapshot sends the whole graph in one frame (the dominant connection cost); `delete_page`'s emptiness check scans graph objects; room and login-throttle state are in memory, so the server is single-instance; disabling a user does not close an open WebSocket.
- The repository contains a generator and a latency probe, but **no measured results**, so actual figures are unknown.

## Summary

Validated typed messages enter through the gateway and protocol layer. The graph engine applies them as short transactions protected by expiring leases, ordered locking, version checks and cascade closures. The realtime layer broadcasts the committed result through safe per-client queues, and small catalog modules keep shared lists identical. Idempotent migrations and admin, perf and test tooling keep the system operable. Together these give a team one consistent, conflict-safe drawing.
