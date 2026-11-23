# Project: Concurrent Multi-User Network Graph Designer (Visio Clone)

## Overview
A real-time, collaborative desktop network diagramming application featuring Visio-like capabilities (stencil palettes, snap-to-grid, magnetic ports, A* orthogonal connectors, smart containers, alignment guides) with pessimistic object-level locking and per-user Undo/Redo.

## Tech Stack & Architecture
- **Frontend (`/frontend`)**: C++17, CMake, **Qt6** (`Widgets`, `WebSockets`). Uses `QGraphicsScene`/`QGraphicsView` for canvas rendering and `QUndoStack` for local command history.
- **Backend (`/backend`)**: Python 3.11+, **FastAPI**, **`asyncpg`**. Manages WebSocket rooms, throttled state broadcasts, and background lock TTL sweeping.
- **Database**: **PostgreSQL 16+** using `JSONB` for flexible shape geometry/waypoints and row-level pessimistic locking (`SELECT ... FOR UPDATE`).

## Build & Run Commands
- **Start DB & Backend**: `docker-compose up -d db && cd backend && uvicorn server:app --reload --port 8000`
- **Run Backend Tests**: `cd backend && pytest -v`
- **Build C++ Frontend**:
  ```bash
  cmake -B frontend/build -S frontend -DCMAKE_BUILD_TYPE=Debug
  cmake --build frontend/build -j\$(nproc)
  ```
- **Run C++ Tests**: `ctest --test-dir frontend/build --output-on-failure`

## Critical Engineering Rules (DO NOT VIOLATE)
1. **Deadlock Prevention**: Whenever locking multiple UUIDs in PostgreSQL (e.g., dragging a container with child nodes or deleting a node with attached edges), **always sort the UUID list lexicographically** before executing `SELECT ... FOR UPDATE`.
2. **Protocol Parity**: Any change to WebSocket JSON message schemas MUST be updated simultaneously in `backend/` and `frontend/` according to `.claude/skills/sync-protocol/SKILL.md`.
3. **Undo/Redo Safety**: Never implement global state rollbacks. Undo/Redo must use `QUndoCommand` deltas, acquire a pessimistic lock on the target object(s) first, and verify `expected_version` on the server so User A never silently overwrites User B's newer edits.
4. **Drag Throttling**: Throttle `mouseMoveEvent` WebSocket `UPDATE` emissions on the C++ client to **50ms intervals** (`QElapsedTimer`) to prevent flooding PostgreSQL.
5. **Memory & Ownership in Qt**: Use Qt parent-child ownership for `QGraphicsItem` and `QObject` subclasses; avoid raw `new` without a parent or smart pointer.

## Status
See `progress.md` for completed work, decisions, open issues and next steps.
