Read CLAUDE.md and all files in .claude/. 
1. Create docker-compose.yml and backend/migrations/001_init.sql using the schema in sync-protocol.
2. Delegate to python-pg-backend to implement backend/server.py and async concurrency tests.
3. Delegate to cpp-qt-architect to scaffold frontend/CMakeLists.txt, VisioScene, VisioNodeItem, VisioEdgeItem (with A* routing), and QUndoStack lock-before-undo logic.
