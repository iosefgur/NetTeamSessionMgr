# Progress — Net Team Session Manager (Network Designer)

_Last updated: 2026-11-23 · HEAD `5f2a16d` on `main` · WebSocket protocol v1.13 · DB migrations 001–007_

## Completed work
- **Core collaboration:** a Qt6 client and a FastAPI/asyncpg server with PostgreSQL. Shapes, containers and connectors use object-level pessimistic edit locks: a shape and its connections are locked while someone edits them. Undo/Redo is per user, built on `QUndoCommand` deltas with `expected_version` checks. Login uses credentials, and each user can have only one client open at a time.
- **Editing:** Shared Team Shapes library (undoable). Copy, paste, duplicate and group. Multi-shape drag, dragging existing shapes into and out of containers (protocol v1.13, one undo step), resize handles, arrow-key nudge, in-place text editing, and reconnecting or reshaping connectors.
- **Diagram features:** multiple pages and layers, with a layer tree and live preview. Re-Layout offers hierarchy, radial, circular and grid layouts. Also line jumps, Data Graphics with Reports, two-way links between shapes on any page, Find (Ctrl+F), and zoom tools with Previous/Next View.
- **Network validation:** team-wide rules, a Problems pane (F8), Bulk Edit, Connector Data and problem markers.
- **Import/export:** Visio (`.vsdx/.vstx/.vssx`), CSV, SVG, EMF and DXF.
- **Performance:** `UPDATE_BATCH` and `CREATE_BATCH` apply many changes in one transaction. Rerouting uses multiple cores. A snapshot loads as one batch, so a 14k-object diagram opens in about 3 s. A 3000-node perf database is available (`perf_server_start.bat`).
- **Delivery:** a user manual (MD/HTML/PDF plus in-app F1 Help), a GitHub installer (`install.ps1`), `db_tool.py` (create, migrate, backup, restore, copy, drop) and client presentations.

## Architectural decisions
- **Locking order:** multi-object locks always take UUIDs in sorted order (`SELECT … FOR UPDATE`) to prevent deadlocks. Batch operations are all-or-nothing.
- **No global rollback:** every undo step locks its targets and is version-checked, so one user can never silently overwrite another user's newer edit.
- **Batching over chatty messages:** paste, import, undo of deletes, layout and multi-object moves all use the batch messages. The client applies a batch in one pass and reroutes each connector once.
- **Throttling:** live drag `UPDATE`s are sent at most every 50 ms (`QElapsedTimer`).
- **Protocol parity:** every schema change bumps the protocol version and updates the backend, the frontend and `.claude/skills/sync-protocol` together.
- **One database per session:** a database holds pages, shapes, rules, libraries and users. There is no Save button because the server persists every change as it happens.
- **Re-parenting (v1.13):** `UPDATE`/`UPDATE_BATCH` take an optional `parent_id`. Only the moved shape needs the user's edit lock. The server serialises re-parents with an advisory lock, then row-locks the shapes and their new containers in sorted order, and rejects cycles. The client carries the parent change as a `@parent` pseudo-property in ordinary property deltas.
- **Shared page state:** layers and Data Graphics live on the page row (JSONB) and change through `PageCommand`.

## Active bugs / open issues
- DWG import is not supported; the workaround is to export DXF from the CAD tool.
- `visio-templates/` (untracked) holds Microsoft template files (`tf*.vstx/.vsdx`, `NetD.vsdx`, `tmp.vssm`). They are for testing Visio import and should not be committed.

## Next steps
1. Test Visio import against the templates in `visio-templates/` and fix any fidelity gaps.
2. Keep the user manual up to date with each feature commit (`user-manual` agent).
3. Keep each "every action is undoable" audit current as new commands are added.
