---
name: sync-protocol
description: Canonical JSON WebSocket message contract, PostgreSQL schema, and locking/versioning rules shared between the C++ client and Python server. Load whenever modifying network communication or database schemas.
---

# WebSocket Synchronization & Locking Protocol

## Endpoint
`ws://<host>:8000/ws/{user_id}` with header `Authorization: Bearer <token>` (login required since v1.4, see "Authentication").

## Database Schema (`graph_objects` & `graph_edges`)
- `graph_objects`: `id (UUID PK)`, `object_type ('NODE'|'CONTAINER'|'EDGE')`, `parent_id (UUID NULL)`, `properties (JSONB)`, `locked_by (VARCHAR NULL)`, `lock_expires_at (TIMESTAMPTZ NULL)`, `version (INT DEFAULT 1)`.
- `graph_edges`: `edge_id (UUID PK FK)`, `source_node_id (UUID FK)`, `target_node_id (UUID FK)`, `source_port (VARCHAR)`, `target_port (VARCHAR)`.

## Client -> Server Messages
1. **Acquire Lock(s)** (Must sort `ids` before DB query):
   `{"action": "LOCK", "req_id": 101, "ids": ["uuid-1", "uuid-2"]}`
2. **Create Object** (Broadcasts immediately):
   `{"action": "CREATE", "id": "uuid-3", "object_type": "NODE", "parent_id": null, "properties": {"x": 100, "y": 100, "label": "Router"}}`
3. **Update Properties** (Requires active lock; `expected_version` is optional, used during Undo/Redo):
   `{"action": "UPDATE", "id": "uuid-1", "properties": {"x": 240, "y": 180}, "expected_version": 4}`
4. **Delete Object(s)** (Requires lock on target object AND all connected edges):
   `{"action": "DELETE", "ids": ["uuid-1", "edge-uuid-9"]}`
5. **Release Lock(s)**:
   `{"action": "UNLOCK", "ids": ["uuid-1", "uuid-2"]}`

## Server -> Client Events
1. **Initial Snapshot** (Sent on connect):
   `{"event": "INIT_GRAPH", "objects": [...], "edges": [...]}`
2. **Lock Acknowledgement** (Unicast to requester):
   `{"event": "LOCK_ACK", "req_id": 101, "success": true, "ids": ["uuid-1", "uuid-2"], "locked_by": "User_A"}`
3. **Lock Broadcast** (Broadcast to other clients):
   `{"event": "OBJECT_LOCKED", "ids": ["uuid-1", "uuid-2"], "locked_by": "User_A"}`
4. **Update Broadcast**:
   `{"event": "OBJECT_UPDATED", "id": "uuid-1", "properties": {...}, "version": 5}`
5. **Optimistic Version Conflict** (Unicast when `expected_version != db.version` during Undo/Redo):
   `{"event": "CONFLICT", "id": "uuid-1", "current_version": 6, "current_properties": {...}}`
6. **Unlock Broadcast** (Sent on explicit `UNLOCK`, disconnect, or 30s TTL expiry):
   `{"event": "OBJECT_UNLOCKED", "ids": ["uuid-1"]}`

## Protocol Additions (v1.1, implemented in `backend/server.py`; frontend must match)

### Common
- Every client message MAY carry `"req_id"` (int or string). It is echoed in `LOCK_ACK`, `CONFLICT`, `ERROR` and `OBJECT_CREATED`.
- All UUIDs are emitted as canonical lowercase strings. Id lists in server events are sorted lexicographically.
- Locks belong to the `user_id` in the URL (max 64 chars; longer ids are rejected with close code 1008). A user's locks are released when that user's **last** connection closes.
- Lock TTL is 30 s. A successful `UPDATE` refreshes the TTL of that object; re-sending `LOCK` for ids you already hold refreshes them too (use this as a heartbeat during long edits).

### Snapshot shapes (`INIT_GRAPH`, `OBJECT_CREATED`)
- Object: `{"id", "object_type", "parent_id", "properties", "locked_by", "lock_expires_at", "version"}` (`locked_by`/`lock_expires_at` are `null` when unlocked or expired; `lock_expires_at` is ISO-8601).
- Edge: `{"edge_id", "source_node_id", "target_node_id", "source_port", "target_port"}`.
- Events broadcast while `INIT_GRAPH` is being built are delivered right after it and may already be reflected in it: clients MUST ignore `OBJECT_UPDATED` whose `version` <= their known version, and treat create/delete idempotently.

### LOCK semantics
- All-or-nothing. Succeeds only if every row is unlocked, expired, or already held by the caller.
- Locking a `CONTAINER` also locks all of its descendants (recursive). The success `LOCK_ACK.ids` and `OBJECT_LOCKED.ids` contain the **full expanded set** (sorted).
- Failure: `{"event": "LOCK_ACK", "req_id": 101, "success": false, "ids": [<requested, sorted>], "locked_by": "User_B" | null, "reason": "LOCKED" | "NOT_FOUND" | "BUSY", "message": "..."}` (`locked_by` = current holder when `reason == "LOCKED"`).
- `UNLOCK` of a container also releases descendants held by the caller. Ids not held by the caller are silently ignored; `OBJECT_UNLOCKED` is broadcast (to everyone) only for ids actually released.

### CREATE for edges
`{"action": "CREATE", "id": "edge-uuid", "object_type": "EDGE", "parent_id": null, "properties": {"waypoints": [], "style": "orthogonal"}, "source_node_id": "uuid-1", "target_node_id": "uuid-2", "source_port": "EAST", "target_port": "WEST"}`
- `source_node_id`/`target_node_id` are required for `EDGE` and forbidden otherwise; they must reference existing `NODE`/`CONTAINER` objects. Ports default to `EAST`/`WEST` (max 20 chars).
- `parent_id`, if given, must reference an existing `CONTAINER`. No lock is required to create; the new object starts unlocked at `version` 1.

### UPDATE / CONFLICT
- `UPDATE` requires the caller's **unexpired** lock, else `ERROR` with `code: "LOCK_REQUIRED"`. `properties` is shallow-merged into the stored JSON (`properties || patch`).
- `OBJECT_UPDATED` is broadcast to **all** clients including the sender (the sender learns the new `version` for its undo stack) and carries `"updated_by": "<user_id>"`; `properties` is the full merged object.
- `CONFLICT` additionally carries `"req_id"` and `"expected_version"`. No write happens.

### DELETE semantics
- The delete set = requested ids + all descendants of any container in it + every edge attached (as source or target) to any object in that set.
- The caller must hold an unexpired lock on **every** id in that set, else `ERROR` `LOCK_REQUIRED` whose `ids` lists the ids missing a lock (the client can LOCK them and retry). Unknown ids -> `ERROR` `NOT_FOUND`.

### New Server -> Client events
7. **Object Created** (broadcast to all, including the creator):
   `{"event": "OBJECT_CREATED", "req_id": 5, "created_by": "User_A", "object": {<object>}, "edge": {<edge>} | null}`
8. **Object(s) Deleted** (broadcast to all; includes cascaded descendants and edges):
   `{"event": "OBJECT_DELETED", "ids": ["edge-uuid-9", "uuid-1"], "deleted_by": "User_A"}`
9. **Error** (unicast to the sender; the connection stays open):
   `{"event": "ERROR", "code": "LOCK_REQUIRED", "message": "...", "action": "UPDATE" | null, "req_id": 7 | null, "ids": ["uuid-1"]}`
   Codes: `INVALID_JSON`, `INVALID_MESSAGE` (Pydantic validation failure; `message` holds the error JSON), `LOCK_REQUIRED`, `NOT_FOUND`, `ALREADY_EXISTS`, `INVALID_REFERENCE`, `BUSY` (row-lock wait timed out; retry), `DEADLOCK` (should never occur), `INTERNAL_ERROR`.

## Client Conventions (v1.1, frontend)
- **Coordinates**: `properties.x`/`y` of an object with a non-null `parent_id` are **relative to its container's** top-left; top-level objects use scene coordinates.
- **Property keys** read/written by the Qt client: `x`, `y`, `width`, `height`, `label`, `shape`, `collapsed` (containers), `waypoints` (`[{"x":..,"y":..}]`; `[[x,y]]` also accepted), `style`. A `null` value in an UPDATE patch clears the key client-side.
- **DELETE has no `expected_version`**: undo/redo of deletes verifies versions client-side after `LOCK_ACK` (small known race).
- **DELETE `LOCK_REQUIRED`**: the client does NOT auto-lock the extra ids and retry (that could cascade-delete edges another user just attached, which undo can't restore); it aborts and asks the user to retry.
- **Reconnect**: receiving `INIT_GRAPH` clears the local undo stack.

## Stencil Libraries (v1.2 personal, v1.3 shared scope; `backend/library.py`)

### Storage
- `stencil_categories (id UUID PK, owner_id VARCHAR(64), name, sort_order, version, updated_at)` and `stencil_items (id UUID PK, category_id FK ON DELETE CASCADE, name, shape, width, height, properties JSONB, style JSONB, sort_order, version, updated_at)`.
- A personal library belongs to `owner_id = <user_id>` and is seeded with defaults on first connect.
- The **shared (team) catalog** belongs to `owner_id = ''` (`library.SHARED_OWNER`). User ids are 1-64 chars, so no user can own those rows; the per-owner checks therefore also keep the two scopes apart (a message in one scope gets `NOT_FOUND` for ids of the other). It is not seeded.

### Client -> Server (all accept optional `"scope": "personal" | "shared"`, default `"personal"`)
- `{"action": "LIBRARY_GET", "req_id": 1, "scope": "shared"}`
- `{"action": "CATEGORY_UPSERT", "category": {"id", "name", "sort_order", "items"?: [<item>]}, "expected_version"?: 3, "scope"}` - create (with optional items) or rename/reorder (`items` forbidden on update).
- `{"action": "CATEGORY_DELETE", "id": "...", "scope"}` - cascades to its items.
- `{"action": "ITEM_UPSERT", "item": {"id", "category_id", "name", "shape", "width", "height", "properties", "style", "sort_order"}, "expected_version"?: 2, "scope"}` - create or update (may move between categories of the same scope).
- `{"action": "ITEM_DELETE", "id": "...", "scope"}`

### Server -> Client
- `{"event": "LIBRARY", "req_id": 1 | null, "scope": "personal" | "shared", "categories": [{"id", "name", "sort_order", "version", "items": [{..., "category_id", "version"}]}]}`
  - Sent on connect for the personal scope only. Clients request the shared catalog with `LIBRARY_GET` scope `shared`.
  - After every successful change the full library of that scope is pushed: personal -> every connection of that user; shared -> **every** connection. The requester's copy carries its `req_id` (others get `null`).
- Failures: `ERROR` with the request's `req_id` (`NOT_FOUND`, `CONFLICT` on stale `expected_version`, `ALREADY_EXISTS`, `INVALID_MESSAGE`). After `CONFLICT` the server also unicasts a fresh `LIBRARY` of that scope with the same `req_id`.

### Client conventions (Qt)
- `SyncClient::sendLibraryOp(msg, context, cb)` resolves `cb` on the `LIBRARY` / `ERROR` carrying its `req_id`.
- Library undo/redo (`LibraryHistory`) is separate from the drawing's stack; each step records the before/after state of one category or item **in its scope** and is refused unless the object still matches what that step left (a change by another session/user blocks it).

## Authentication (v1.4; `backend/auth.py`, `migrations/003_users.sql`, client `net/AuthClient`, `ui/LoginDialog`)

### HTTP endpoints (same host/port; `ws` -> `http`, `wss` -> `https`)
- `POST /auth/register` `{"user_id","password"}` -> `200 {"user_id","token","expires_at"}`. Disabled with server env `VISIO_ALLOW_SIGNUP=0` (-> 403 `SIGNUP_DISABLED`).
- `POST /auth/login` `{"user_id","password"}` -> same 200 body.
- `POST /auth/logout` header `Authorization: Bearer <token>` -> `200 {"status":"ok"}` (session deleted).
- Errors: `{"code","message"}` with status 400 `INVALID_USER_ID` / `WEAK_PASSWORD`, 401 `INVALID_CREDENTIALS` (same message for unknown user and wrong password), 403 `ACCOUNT_DISABLED` / `SIGNUP_DISABLED`, 409 `USER_EXISTS` (case-insensitive), 429 `TOO_MANY_ATTEMPTS` (5 failures / 5 min per user name). Malformed bodies -> FastAPI 422.
- Rules: user_id `^[A-Za-z0-9_.@-]{1,64}$`; password 8-256 chars. Signing up with a user_id used before accounts existed claims that user's data (libraries, locks are keyed by user_id).

### Storage
- `users(user_id PK, password_hash 'scrypt$n$r$p$salt$hash', disabled, created_at, password_changed_at)`, unique `lower(user_id)`.
- `user_sessions(token_hash = sha256 hex of the token PK, user_id FK ON DELETE CASCADE, expires_at)`; TTL 7 days. Tokens are never stored in clear, passwords never stored at all.
- Admin: `python manage_users.py list | add <user> | passwd <user> | disable <user> | enable <user>` (passwd/disable end the user's sessions).

### WebSocket
- The server accepts, then closes with code **4401** (reason text for the user) if the token is missing, invalid, expired, disabled, or belongs to another user_id than the URL. No `INIT_GRAPH` is sent in that case.
- **One client per user.** A user connected from one client cannot be connected from another:
  - `POST /auth/login` -> 409 `ALREADY_CONNECTED` (checked after the password) unless the request carries `Authorization: Bearer <token>` of the session that is connected (the same client logging in again).
  - WebSocket with a valid token of a *different* session than the connected one -> closed with **4409** (reason "<user> is already logged in on another client; ...").
  - WebSocket with the *same* session token as the connected one (the client reconnecting after a network drop) -> the stale connection is closed with **4000** and the new one takes over (locks stay with the user).
  - A crashed client's connection is dropped when the OS closes the socket; a silently lost one after the WebSocket ping timeout (~40 s).
- Client: on any close code 4000-4999 `SyncClient` stops reconnecting and emits `authenticationRequired(reason)`; `MainWindow` shows the login dialog with the reason. Any other close keeps the auto-reconnect with the same token. Re-logging in as the user this window is already connected as keeps the current connection.
- The password is only sent to `/auth/*`; use `wss://` / `https://` (TLS) whenever the server is not on localhost.

## Limits (v1.5)
- `ids` lists (LOCK, UNLOCK, DELETE) accept up to **20000** UUIDs per message (`MAX_IDS_PER_MESSAGE`), so undoing a File > Import (one `CreateObjectsCommand`, up to 20000 objects) can lock and delete everything in one step. Raised from 1000; no message shape changed.
- Clients may pipeline CREATE messages (the UndoCoordinator keeps up to 200 in flight): the server handles one socket's messages in order, so a parent CREATE sent first exists before its children's.

## Validation Rules (v1.6; `backend/rules.py`, `migrations/004_validation_rules.sql`, client `model/ValidationRules`, `model/Validator`)
Team-wide rules for the Problems pane. The server only stores/broadcasts them; every client evaluates them locally.

### Storage
- `validation_rules(id UUID PK, name VARCHAR(128), kind VARCHAR(32), severity 'error'|'warning'|'info', enabled BOOL, params JSONB, sort_order INT, version INT, updated_by, updated_at)`.
- Default rules (`rules.DEFAULT_RULES`) are inserted once (`validation_rules_seeded`); deleting them all does not re-seed.

### Client -> Server
- `{"action":"RULES_GET","req_id":1}`
- `{"action":"RULE_UPSERT","req_id":2,"rule":{"id","name","kind","severity","enabled","params","sort_order"},"expected_version":3}` - `expected_version` null: no check; `0`: the rule must not exist yet (create / undo of a delete); `n`: must be at version n.
- `{"action":"RULE_DELETE","req_id":3,"id":"uuid","expected_version":3}`
- `kind` is one of: `unconnected`, `required`, `pattern`, `port_capacity`, `unique`, `ends_equal`, `same_subnet`, `link_matches_ends`, `interface_unique`, `link_required` (anything else -> `INVALID_MESSAGE`). `params`: at most 32 entries of text / number / bool / null or lists of those.

### Server -> Client
- `{"event":"RULES","req_id":...,"rules":[{..., "version", "updated_by", "updated_at"}]}` - the requester's reply carries its `req_id`; after every change the full list is broadcast to all other connections with `req_id: null`.
- Errors: `CONFLICT` (stale `expected_version`; the requester is resynced with a `RULES` event), `NOT_FOUND`, `LIMIT` (500 rules).

### Rule params (kind -> keys)
- shape rules: `applies_to` (list of shape kinds; empty = every non-container shape) plus `unconnected`: -, `required`: `property`, `pattern`: `property`, `preset` (`ipv4` | `ipv4_cidr` | `hostname` | `mac` | `interface` | `custom`), `pattern`, `allow_empty`, `port_capacity`: `property` (default `port_count`), `unique`: `property`, `ignore_case`.
- connector rules: `ends_equal`: `property`, `ignore_empty`; `same_subnet`: `property`, `prefix`; `link_matches_ends`: `link_property`, `device_property`; `interface_unique`: -; `link_required`: `property`.

### Connector Data
- Connectors carry Shape-Data-like values in `properties.data`: defaults `source_interface`, `target_interface`, `speed`, `vlan` (new connectors are created with them; no message shape changed).

## Links (v1.12, client only; no message shape changed)
- Any `NODE` or `CONTAINER` may carry `properties.link_target = "<uuid of another node / container, on any page>"`; `""` (or no key) = no link. The shape keeps its kind, ports, connectors, validation and reports.
- Links are two-way pairs: A -> B always comes with B -> A. Linking, re-linking and removing are one client step over every shape involved (A, B, and the far side of any pair A or B leaves, which is set to `""`): one `LOCK` of all ids (sorted, CLAUDE.md rule 1), one `UPDATE {link_target}` each with `expected_version`, one `UNLOCK` (like `MultiPropertyCommand`). Removing sends `""`, not `null`. Undo/redo needs nothing new on the server.
- The target is NOT a foreign key: deleting the target leaves the link in place (the client shows a red badge); undoing the delete restores the same id and heals it. The server never needs to lock the target when a link changes.
- Paste remaps `link_target` when the target is in the same clip.
- Following a link is local (view history entry with its page id); nothing is sent.

## Groups & Clipboard (v1.7, client only; no message shape changed)
- **Groups**: `properties.groups` = `["<outermost group uuid>", ..., "<innermost>"]` on shapes and connectors. Group = one `UPDATE` per member prepending a new uuid (one multi-object undo step, members locked together, sorted); Ungroup removes the first entry (`[]` when none left). Selecting a member selects its outermost group; dragging moves all members.
- **Multi-shape drag**: one `LOCK` for the leader + every other selected shape / group member (sorted, CLAUDE.md rule 1); live `UPDATE`s every 50 ms for the leader and up to 20 followers (more: final positions only); final `UPDATE` per moved shape, then one `UNLOCK`. Undo/redo of the move: one command over all shapes (`expected_version` per shape).
- **Clipboard** (`model/Clipboard`): copies are plain `CREATE`s with fresh uuids; parents, connector ends and group ids are remapped; connectors are copied only with both ends. System-clipboard MIME `application/x-netteam-diagram+json` (`{"format":"netteam-diagram-clip","version":1,"bounds":{..},"objects":[..]}`), so copies paste across windows / sessions / users.

## Pages & Layers (v1.8; `backend/pages.py`, `migrations/005_pages.sql`, client `model/Pages`, `undo/PageCommands`)

### Storage
- `pages(id UUID PK, name VARCHAR(128), sort_order INT, layers JSONB, version INT, updated_by, updated_at)`; the migration creates the default page `00000000-0000-0000-0000-000000000001` ("Page-1") when the table is empty.
- `layers`: `[{"id","name","visible","locked","print","color"}]` (max 64; `color` `#RRGGBB` or null).
- Objects: `properties.page` = page id (missing -> the default page; unknown -> the client shows it on the first page); `properties.layers` = layer ids of that page. A connector is shown on its shapes' page; container contents on their container's page.

### Client -> Server
- `{"action":"PAGES_GET","req_id"}`
- `{"action":"PAGE_UPSERT","req_id","page":{id,name,sort_order,layers},"expected_version":0|n|null}` (0 = must not exist).
- `{"action":"PAGE_DELETE","req_id","id","expected_version"}`: refused with `NOT_EMPTY` while objects remain (`COALESCE(properties->>'page', default)`), `LAST_PAGE` for the last page; locks every page row in id order.

### Server -> Client
- `{"event":"PAGES","req_id","pages":[{id,name,sort_order,layers,version,updated_by,updated_at}]}` to everyone after a change (the requester's copy carries its `req_id`); `ERROR` (`CONFLICT` + resync, `NOT_FOUND`, `NOT_EMPTY`, `LAST_PAGE`, `LIMIT`).
- `INIT_GRAPH` also carries `"pages"` (applied before the objects, so a client never shows every page at once).

### Client conventions (Qt)
- Page operations are `GraphCommand`s on the drawing's undo stack: `NetPlan.pageOpsBefore/After` run before creates / after deletes. Deleting a page = locked `DELETE` of its objects, then `PAGE_DELETE`; undo = `PAGE_UPSERT(expected 0)`, then `CREATE` of the snapshot.
- Rule 3 for pages: `PageSet` counts page lists in which another user changed a page; undo / redo is refused when that happened after the command last applied (versions alone are not enough: a re-created page restarts at version 1).
- New objects get the current page and the user's active layer (local setting); pasted copies drop the source's `page` / `layers`.
- Layers: hidden when ALL of an object's layers are hidden; locked (not selectable / draggable / editable) when ANY is locked; exports skip objects only on non-printing layers; `color` overrides the shape outline.

## Batch Updates (v1.9; `handle_update_batch` in `backend/server.py`, client `SyncClient::updateBatch`)
- `{"action":"UPDATE_BATCH","req_id","items":[{"id","properties","expected_version"?}]}` (1..20000 items, each id once): one transaction, rows locked `ORDER BY id FOR UPDATE` (CLAUDE.md rule 1), **all or nothing**.
- Success: the usual `OBJECT_UPDATED` per object to everyone (`updated_by` = requester), then `{"event":"UPDATE_BATCH_ACK","req_id","versions":{id: version}}` to the requester.
- Rejection: one `ERROR` with `action:"UPDATE_BATCH"` and the offending `ids`: `NOT_FOUND`, `LOCK_REQUIRED` (every object needs the requester's active lock), `CONFLICT` (an `expected_version` mismatch), `INVALID_MESSAGE` (duplicate ids). Nothing is written.
- Client: `UndoCoordinator` sends a command's updates of 2+ distinct objects as `UPDATE_BATCH` chunks of 5000 (Re-Layout, Bulk Edit, align, group, undo / redo of moves); single updates and drags still use `UPDATE`. A batch's own echoes count as pending updates until they arrive (they are not applied twice). Bursts of updates re-route each connector once per event-loop pass.

## Batch Creates (v1.11; `handle_create_batch` in `backend/server.py`, `migrations/007_edge_indexes.sql`, client `SyncClient::createBatch`)
- `{"action":"CREATE_BATCH","req_id","items":[<CREATE fields: id, object_type, parent_id?, properties?, source_node_id?, target_node_id?, source_port?, target_port?>]}` (1..20000 items, each id once): one transaction (two multi-row INSERTs), **all or nothing**. Items may reference each other in any order (parents, connector ends); references to existing objects are `FOR KEY SHARE` locked `ORDER BY id` (CLAUDE.md rule 1), like `CREATE`.
- Success: ONE `{"event":"OBJECTS_CREATED","req_id","created_by","objects":[{"object":<as OBJECT_CREATED.object>,"edge":<graph_edges row or null>}]}` to everyone, in item order (it also answers the requester; versions are the objects' `version`).
- Rejection: one `ERROR` with `action:"CREATE_BATCH"` and the offending `ids`: `ALREADY_EXISTS`, `INVALID_REFERENCE` (missing reference, parent not a CONTAINER, connector end is an EDGE, parent cycle inside the batch), `INVALID_MESSAGE` (duplicate ids). Nothing is written.
- Client: `UndoCoordinator` sends a command's 2+ creates as `CREATE_BATCH` chunks of 5000, shapes by nesting depth first and connectors last (paste, duplicate, Ctrl+drag copy, import, undo of a delete / page delete, reconnect); a single create still uses `CREATE`. `VisioScene::ensureObjects` applies `OBJECTS_CREATED` in one pass: one `objectsChanged`, each connector routed once (on all cores) after the batch. Undo commands re-apply only objects still missing (the echo created them).
- Rerouting: shapes that appear or move only reroute connectors whose current route passes within the router's clearance of their new area (an added obstacle cannot shorten a route); areas a shape left still reroute every connector whose route window meets them.
- `graph_edges(source_node_id)` and `(target_node_id)` are indexed (007, applied at server start): deleting shapes cascades to their connectors without scanning the table.

## Re-Layout & Line Jumps (client only; no message changes)
- Re-Layout (`core/Layout`, Design tab): hierarchy (top-down / left-right), radial, circular, compact grid, for the selection (2+ shapes) or the whole current page; container contents move with their container. One `MultiPropertyCommand` (x / y, plus `waypoints: []` for manually routed connectors among the moved shapes) under an `EditLock` -> `UPDATE_BATCH`.
- Line jumps (`core/LineJumps`): computed locally for visible connectors 80 ms after routing settles; the more horizontal segment hops. Not stored in the database; a per-user view option (Design > Line Jumps).

## Data Graphics & Reports (v1.10; `migrations/006_page_graphics.sql`, client `model/DataGraphics`, `model/Report`)
- `pages.graphics JSONB` (default `{}`), sent / stored with the page (`PAGE_UPSERT.page.graphics`, `PAGES`, `INIT_GRAPH.pages`): `{"items":[{"type":"text|color|icon|bar","key","position"?,"label"?,"map"?,"min"?,"max"?}],"legend":bool}`; at most 16 items, 32 KB. Interpreted by the clients only (`DataGraphics::fromJson`); unknown fields are kept.
- Changing a page's data graphics is a `PageCommand` (one undo step, rule 3 as for other page changes).
- Reports (`model/Report`) are client-side only: no messages.

## Direct Editing (client only; no message changes)
- Resize by handles: the drag protocol (LOCK, throttled `UPDATE` of `x/y/width/height`, final `UPDATE`, `UNLOCK`); the undo step is a `PropertyCommand` created as already applied.
- Arrow-key nudge, in-place text edits, connector reshaping (`waypoints`): `EditLock`, then a (Multi)PropertyCommand.
- Reconnect (dragging a connector end to another port): the server keeps `graph_edges` ends fixed, so a `ReplaceObjectsCommand` CREATEs a copy with the new ends (same properties minus `waypoints`, new id) and DELETEs the old connector under its lock; undo re-creates the original id.

## Re-parenting (v1.13; `handle_update` / `handle_update_batch` in `backend/server.py`, client `VisioScene::commitReparentDrop`)
- `UPDATE` and every `UPDATE_BATCH` item MAY carry `"parent_id"`: a container uuid moves the object into that container, `null` moves it to the top level; leaving the key out keeps the current parent. `properties` stays required (send `{}` for a pure re-parent); its `x`/`y` should be the position in the **new** frame (relative to the new container, scene coordinates at the top level).
- Requirements: the caller's active lock on the moved object only (the containers need no edit lock, so other users can keep editing their contents). The new parent must exist and be a `CONTAINER`; an `EDGE` cannot be re-parented; the object must not end up inside itself or its own contents (checked on the tree as it will be after the whole batch). Failure: `ERROR` `INVALID_REFERENCE` (ids = the offending objects or parents); `INVALID_MESSAGE` for `parent_id == id`. `expected_version` / `CONFLICT` / `LOCK_REQUIRED` as for any update. A batch stays all or nothing.
- Locking: a transaction that re-parents first takes `pg_advisory_xact_lock(REPARENT_ADVISORY_KEY)` (serialises concurrent moves, so two "X into Y" / "Y into X" moves cannot both pass the cycle check), then row-locks the moved objects AND their new containers in one `ORDER BY id FOR UPDATE` pass (CLAUDE.md rule 1). A concurrent DELETE of the new container either waits or makes the move fail with `INVALID_REFERENCE`; a DELETE of the old container needs the caller's lock on the moved object anyway.
- `OBJECT_UPDATED` now always carries `"parent_id"` (string or `null`), for every update.
- Client conventions (Qt): the client-only pseudo-property `"@parent"` (`kParentKey`, `""` = top level) rides in property deltas; `SyncClient::update` / `updateBatch` turn it into `parent_id` and `handleUpdated` adds it to the emitted properties. `VisioScene` strips it before storing properties (`applyPropertiesLocal`, `onObjectUpdated`) and re-parents the item first, then applies `x`/`y`.
- A drag whose shapes land in another container (topmost expanded, visible container under the shape's centre, `VisioScene::dropContainerFor`) becomes one `MultiPropertyCommand` "Move into Container" (`x`, `y`, `@parent`, plus `page` when a shape leaves to the top level) submitted with the drag's locks adopted; a refused Do shows the server-confirmed properties again (`GraphCommand::onFailed`). Undo / redo are version-checked like every other step (rule 3).
