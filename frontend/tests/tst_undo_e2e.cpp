// End-to-end undo/redo against a running backend (CLAUDE.md rule 3).
// Skipped unless VISIO_E2E_URL is set, e.g.
//   VISIO_E2E_URL=ws://127.0.0.1:8799  (server started on a throwaway database)
//
// User A performs every kind of undoable command, then undoes the whole stack
// and redoes it again; every step must succeed. User B is an observer that
// verifies the server state, and finally makes a foreign edit that must block
// A's undo of the same object.
#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "model/LibraryHistory.h"
#include "model/StencilLibrary.h"
#include "model/ValidationRules.h"
#include "core/Layout.h"
#include "io/CsvFormat.h"
#include "net/AuthClient.h"
#include "net/SyncClient.h"
#include "undo/EditLock.h"
#include "undo/GraphCommands.h"
#include "undo/PageCommands.h"
#include "model/DataGraphics.h"
#include "model/Pages.h"
#include "undo/UndoCoordinator.h"
#include "ui/LayersDialog.h"
#include "ui/MainWindow.h"
#include "ui/CanvasView.h"
#include "model/Clipboard.h"

#include <QJsonArray>
#include <QApplication>
#include <QRandomGenerator>
#include <QMimeData>
#include <QClipboard>
#include <QUndoStack>
#include <QUuid>
#include <QElapsedTimer>
#include <QTimer>
#include <QTreeWidget>
#include <QtTest>

#include <memory>

using namespace visio;

namespace {

QString uid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

// Connections need a session token: sign up (first time) or log in, then open.
void openAuthenticated(SyncClient& sync, const QString& user)
{
    static QHash<QString, QString> tokens; // one session per test user
    const QUrl server(qEnvironmentVariable("VISIO_E2E_URL"));
    if (!tokens.contains(user)) {
        const AuthClient::Result r =
            AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), /*signUpIfMissing=*/true);
        QVERIFY2(r.ok, qPrintable(r.code + QLatin1String(": ") + r.message));
        tokens.insert(user, r.token);
    }
    sync.open(server, user, tokens.value(user));
}

struct Client {
    SyncClient sync;
    VisioScene scene{&sync};
    QUndoStack stack;
    UndoCoordinator coord{&stack, &scene, &sync};
    int finished = 0;
    QString lastAbort;

    explicit Client(const QString& user)
    {
        QObject::connect(&coord, &UndoCoordinator::busyChanged, &coord, [this](bool busy) {
            if (!busy)
                ++finished;
        });
        QObject::connect(&coord, &UndoCoordinator::statusMessage, &coord,
                         [this](const QString& m, int) { lastAbort = m; });
        bool ready = false;
        QObject::connect(&sync, &SyncClient::initGraph, &sync, [&ready] { ready = true; });
        openAuthenticated(sync, user);
        QTRY_VERIFY_WITH_TIMEOUT(ready, 10000);
    }

    // Runs one coordinator job; returns the abort message ("" on success).
    QString run(const std::function<void()>& start, int timeoutMs = 15000)
    {
        const int before = finished;
        lastAbort.clear();
        start();
        if (!QTest::qWaitFor([&] { return finished > before; }, timeoutMs))
            return QStringLiteral("timeout");
        QTest::qWait(50); // let the echoes of our own writes land
        return lastAbort;
    }
    QString submit(GraphCommand* cmd) { return run([&] { coord.submit(std::unique_ptr<GraphCommand>(cmd)); }); }
    QString undo(int timeoutMs = 15000) { return run([&] { coord.requestUndo(); }, timeoutMs); }
    QString redo(int timeoutMs = 15000) { return run([&] { coord.requestRedo(); }, timeoutMs); }

    QJsonObject props(const QString& id) const { return scene.currentProperties(id); }
};

ObjectRecord nodeRec(const QString& id, int x, int y)
{
    ObjectRecord r;
    r.id = id;
    r.objectType = kTypeNode;
    r.properties = QJsonObject{{"x", x}, {"y", y}, {"width", 120}, {"height", 70}, {"label", "n"}, {"shape", "router"}};
    return r;
}

ObjectRecord edgeRec(const QString& id, const QString& s, const QString& t)
{
    ObjectRecord r;
    r.id = id;
    r.objectType = kTypeEdge;
    r.properties = QJsonObject{{"waypoints", QJsonArray()}, {"style", "orthogonal"}};
    r.endpoints = EdgeEndpoints{s, t, QStringLiteral("EAST"), QStringLiteral("WEST")};
    return r;
}

// Both clients must agree on a property (B only sees what the server stored).
#define AGREE(id, key, expected)                                                                   \
    do {                                                                                           \
        QTRY_COMPARE_WITH_TIMEOUT(b.props(id).value(QStringLiteral(key)), QJsonValue(expected), 5000); \
        QCOMPARE(a.props(id).value(QStringLiteral(key)), QJsonValue(expected));                    \
    } while (false)

} // namespace

class TstUndoE2E : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        if (!qEnvironmentVariableIsSet("VISIO_E2E_URL"))
            QSKIP("set VISIO_E2E_URL=ws://host:port of a backend on a throwaway database");
    }

    // v1.13: a drop into / out of a container is one MultiPropertyCommand whose
    // deltas carry the client-only "@parent" key (sent as UPDATE parent_id).
    void reparentIntoAndOutOfContainer()
    {
        Client a(QStringLiteral("E2E_A_") + uid().left(6));
        Client b(QStringLiteral("E2E_B_") + uid().left(6));
        const QString box = uid(), n1 = uid();
        ObjectRecord boxRec = nodeRec(box, 300, 300);
        boxRec.objectType = kTypeContainer;
        boxRec.properties.insert("width", 400);
        boxRec.properties.insert("height", 300);
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {boxRec, nodeRec(n1, 350, 360)}, "Add")), QString());
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.node(n1) != nullptr, 5000);
        const QPointF sceneBefore = a.scene.node(n1)->scenePos();

        auto parentOf = [](Client& c, const QString& id) {
            const VisioNodeItem* n = c.scene.node(id);
            return n ? n->parentObjectId() : QStringLiteral("<missing>");
        };
        auto itemParentIs = [](Client& c, const QString& id, const QString& parent) {
            const VisioNodeItem* n = c.scene.node(id);
            const VisioNodeItem* p = parent.isEmpty() ? nullptr : c.scene.node(parent);
            return n && n->parentItem() == p;
        };

        // Drop n1 into the box: same scene position, coordinates now relative to the box.
        QCOMPARE(a.submit(new MultiPropertyCommand(
                     &a.scene, {{n1, {{"x", 350}, {"y", 360}, {"@parent", ""}}, {{"x", 50}, {"y", 60}, {"@parent", box}}}},
                     "Move into Container")),
                 QString());
        QCOMPARE(parentOf(a, n1), box);
        QVERIFY(itemParentIs(a, n1, box));
        QTRY_COMPARE_WITH_TIMEOUT(parentOf(b, n1), box, 5000);
        QVERIFY(itemParentIs(b, n1, box));
        QCOMPARE(b.scene.node(n1)->scenePos(), sceneBefore);
        QVERIFY(!a.props(n1).contains("@parent")); // never stored as a property
        AGREE(n1, "x", 50);

        // Moving the box moves its new content along (its lock covers n1 now).
        bool locked = false;
        QStringList lockIds;
        a.sync.lock({box}, &a.coord, [&](const SyncClient::LockResult& r) {
            locked = r.success;
            lockIds = r.ids;
        });
        QTRY_VERIFY_WITH_TIMEOUT(locked, 5000);
        QVERIFY(lockIds.contains(n1));
        a.sync.unlock({box});

        // Undo: back to the top level on both clients; redo: inside again.
        QVERIFY2(a.undo().isEmpty(), qPrintable(a.lastAbort));
        QCOMPARE(parentOf(a, n1), QString());
        QVERIFY(itemParentIs(a, n1, QString()));
        QTRY_COMPARE_WITH_TIMEOUT(parentOf(b, n1), QString(), 5000);
        QVERIFY(itemParentIs(b, n1, QString()));
        AGREE(n1, "x", 350);
        QVERIFY2(a.redo().isEmpty(), qPrintable(a.lastAbort));
        QTRY_COMPARE_WITH_TIMEOUT(parentOf(b, n1), box, 5000);

        // A foreign edit of n1 blocks A's undo (rule 3); nothing changes.
        QCOMPARE(b.submit(new PropertyCommand(&b.scene, n1, {{"label", "n"}}, {{"label", "B"}}, "Rename")), QString());
        QTRY_COMPARE_WITH_TIMEOUT(a.props(n1).value("label"), QJsonValue("B"), 5000);
        QVERIFY(!a.undo().isEmpty());
        QCOMPARE(parentOf(a, n1), box);

        // A container cannot go inside its own content: refused, nothing applied.
        const QString inner = uid();
        ObjectRecord innerRec = nodeRec(inner, 10, 10);
        innerRec.objectType = kTypeContainer;
        innerRec.parentId = box;
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {innerRec}, "Add")), QString());
        const int depth = a.stack.count();
        QVERIFY(!a.submit(new MultiPropertyCommand(&a.scene, {{box, {{"@parent", ""}}, {{"@parent", inner}}}},
                                                   "Move into Container"))
                     .isEmpty());
        QCOMPARE(a.stack.count(), depth);
        QCOMPARE(parentOf(a, box), QString());
    }

    void everyCommandUndoesAndRedoes()
    {
        Client a(QStringLiteral("E2E_A_") + uid().left(6));
        Client b(QStringLiteral("E2E_B_") + uid().left(6));
        const QString n1 = uid(), n2 = uid(), e1 = uid(), e2 = uid();

        // 1. create two shapes (stencil drop)
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {nodeRec(n1, 0, 0), nodeRec(n2, 400, 200)}, "Add")), QString());
        // 2. connect them twice
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {edgeRec(e1, n1, n2)}, "Connect")), QString());
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {edgeRec(e2, n2, n1)}, "Connect")), QString());
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.edge(e2) != nullptr, 5000);
        // 3. multi-selection connector properties (the reported case)
        QCOMPARE(a.submit(new MultiPropertyCommand(
                     &a.scene,
                     {{e1, {{"style", "orthogonal"}, {"end_arrow", QJsonValue()}}, {{"style", "straight"}, {"end_arrow", "diamond"}}},
                      {e2, {{"style", "orthogonal"}, {"end_arrow", QJsonValue()}}, {{"style", "straight"}, {"end_arrow", "diamond"}}}},
                     "Connector Properties")),
                 QString());
        AGREE(e2, "end_arrow", "diamond");
        // 4. another command on the same connector afterwards
        QCOMPARE(a.submit(new PropertyCommand(&a.scene, e1, {{"label", QJsonValue()}}, {{"label", "uplink"}}, "Edit Text")), QString());
        // 5. format shapes + connector together (font on mixed selection)
        QCOMPARE(a.submit(new MultiPropertyCommand(&a.scene,
                                                   {{n1, {{"bold", QJsonValue()}}, {{"bold", true}}},
                                                    {n2, {{"bold", QJsonValue()}}, {{"bold", true}}},
                                                    {e1, {{"bold", QJsonValue()}}, {{"bold", true}}}},
                                                   "Bold")),
                 QString());
        // 6. rename + shape data on the same node
        QCOMPARE(a.submit(new PropertyCommand(&a.scene, n1, {{"label", "n"}}, {{"label", "core"}}, "Rename")), QString());
        QCOMPARE(a.submit(new PropertyCommand(&a.scene, n1, {{"data", QJsonValue()}},
                                              {{"data", QJsonObject{{"vlan", 10}}}}, "Set vlan")),
                 QString());
        // 7. move (drag protocol: lock, update, unlock, then push the command)
        {
            bool locked = false;
            a.sync.lock({n1}, &a.coord, [&](const SyncClient::LockResult& r) { locked = r.success; });
            QTRY_VERIFY_WITH_TIMEOUT(locked, 5000);
            int version = 0;
            a.sync.update(n1, {{"x", 60}, {"y", 40}}, std::nullopt, &a.coord,
                          [&](const SyncClient::OpResult& r) { version = r.version; });
            QTRY_VERIFY_WITH_TIMEOUT(version > 0, 5000);
            a.sync.unlock({n1});
            QTest::qWait(100);
            QCOMPARE(a.submit(new MoveNodeCommand(&a.scene, n1, QPointF(0, 0), QPointF(60, 40), version)), QString());
        }
        // 8. delete a shape with both connectors attached
        QCOMPARE(a.submit(new DeleteObjectsCommand(&a.scene, {n2}, "Delete")), QString());
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.edge(e1) == nullptr, 5000);

        const int depth = a.stack.count();
        QCOMPARE(depth, 10);

        // Undo everything, then redo everything; twice, to exercise version chains.
        for (int round = 0; round < 2; ++round) {
            for (int i = depth; i > 0; --i) {
                const QString text = a.stack.command(i - 1)->text();
                QVERIFY2(a.undo().isEmpty(), qPrintable(QStringLiteral("round %1 undo '%2': %3").arg(round).arg(text, a.lastAbort)));
                QCOMPARE(a.stack.index(), i - 1);
            }
            QTRY_VERIFY_WITH_TIMEOUT(b.scene.node(n1) == nullptr, 5000); // back to an empty page
            for (int i = 0; i < depth; ++i) {
                const QString text = a.stack.command(i)->text();
                QVERIFY2(a.redo().isEmpty(), qPrintable(QStringLiteral("round %1 redo '%2': %3").arg(round).arg(text, a.lastAbort)));
                QCOMPARE(a.stack.index(), i + 1);
            }
        }

        // Undo back to just after step 5 and check the server state via B.
        for (int i = 0; i < 4; ++i)
            QVERIFY2(a.undo().isEmpty(), qPrintable(a.lastAbort));
        AGREE(e1, "label", "uplink");
        AGREE(e2, "end_arrow", "diamond");
        AGREE(n1, "bold", true);
        AGREE(n1, "label", "n");
        AGREE(n1, "x", 0);
        // ... and further back past the multi-selection connector change.
        for (int i = 0; i < 3; ++i)
            QVERIFY2(a.undo().isEmpty(), qPrintable(a.lastAbort));
        QTRY_VERIFY_WITH_TIMEOUT(!b.props(e2).contains(QStringLiteral("end_arrow")), 5000);
        AGREE(e2, "style", "orthogonal");
        AGREE(e1, "style", "orthogonal");
    }

    // Rule 3: a foreign edit after A's command blocks A's undo of it.
    void foreignEditBlocksUndo()
    {
        Client a(QStringLiteral("E2E_A_") + uid().left(6));
        Client b(QStringLiteral("E2E_B_") + uid().left(6));
        const QString n = uid();
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {nodeRec(n, 0, 0)}, "Add")), QString());
        QCOMPARE(a.submit(new PropertyCommand(&a.scene, n, {{"fill", QJsonValue()}}, {{"fill", "#ff0000"}}, "Fill")), QString());
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.node(n) != nullptr, 5000);
        QCOMPARE(b.submit(new PropertyCommand(&b.scene, n, {{"fill", "#ff0000"}}, {{"fill", "#00ff00"}}, "Fill")), QString());
        QTRY_COMPARE_WITH_TIMEOUT(a.props(n).value("fill"), QJsonValue("#00ff00"), 5000);

        QVERIFY(!a.undo().isEmpty()); // aborted
        QCOMPARE(a.stack.index(), 2);
        QTRY_COMPARE_WITH_TIMEOUT(b.props(n).value("fill"), QJsonValue("#00ff00"), 5000); // B's edit survives
    }

    // Own later edits (and their undo) must not block undoing an earlier command.
    void ownLaterEditsDoNotBlockUndo()
    {
        Client a(QStringLiteral("E2E_A_") + uid().left(6));
        const QString n = uid();
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {nodeRec(n, 0, 0)}, "Add")), QString());
        QCOMPARE(a.submit(new PropertyCommand(&a.scene, n, {{"fill", QJsonValue()}}, {{"fill", "#111111"}}, "Fill")), QString());
        QCOMPARE(a.submit(new PropertyCommand(&a.scene, n, {{"fill", "#111111"}}, {{"fill", "#222222"}}, "Fill")), QString());
        QCOMPARE(a.undo(), QString());
        QCOMPARE(a.redo(), QString());
        QCOMPARE(a.undo(), QString());
        QCOMPARE(a.undo(), QString()); // the first Fill, after later writes by A itself
        QVERIFY(!a.props(n).contains(QStringLiteral("fill")));
        QCOMPARE(a.undo(), QString()); // and the create
        QVERIFY(a.scene.node(n) == nullptr);
    }

    // Shapes library: separate history, every kind of change undoes/redoes.
    void libraryUndoRedo()
    {
        const QString user = QStringLiteral("E2E_L_") + uid().left(6);
        SyncClient sync;
        StencilLibrary lib;
        LibraryHistory history(&lib, &sync);
        QObject::connect(&sync, &SyncClient::libraryReceived, &lib, &StencilLibrary::setFromJson);
        QString lastStatus;
        QObject::connect(&history, &LibraryHistory::statusMessage, &history,
                         [&lastStatus](const QString& m, int) { lastStatus = m; });
        bool ready = false;
        QObject::connect(&sync, &SyncClient::initGraph, &sync, [&ready] { ready = true; });
        openAuthenticated(sync, user);
        QTRY_VERIFY_WITH_TIMEOUT(ready, 10000);
        sync.requestLibrary();
        QTRY_VERIFY_WITH_TIMEOUT(!lib.categories().isEmpty(), 5000); // seeded defaults
        const QJsonObject initialLibrary = [&] {
            QJsonObject o;
            for (const StencilCategory& c : lib.categories())
                o.insert(c.id, history.categoryState(c.id));
            return o;
        }();

        auto step = [&](const std::function<void()>& f) {
            lastStatus.clear();
            f();
            if (!QTest::qWaitFor([&] { return !lastStatus.isEmpty(); }, 10000))
                return QStringLiteral("timeout");
            return lastStatus.startsWith(QStringLiteral("Saved")) ? QString() : lastStatus;
        };
        const QString cat = uid(), item = uid(), cat2 = uid();
        QJsonObject catJson{{"id", cat}, {"name", "Mine"}, {"sort_order", 99}, {"items", QJsonArray()}};
        QCOMPARE(step([&] { history.submit(new LibraryCommand(LibraryCommand::Category, cat, {}, catJson, "New Category")); }), QString());
        StencilItem it;
        it.id = item;
        it.categoryId = cat;
        it.name = QStringLiteral("Edge router");
        QCOMPARE(step([&] { history.submit(new LibraryCommand(LibraryCommand::Item, item, {}, it.toJson(), "New Shape")); }), QString());
        QJsonObject edited = history.itemState(item);
        edited.insert("name", "Core router");
        edited.insert("properties", QJsonObject{{"vendor", "acme"}});
        QCOMPARE(step([&] { history.submit(new LibraryCommand(LibraryCommand::Item, item, history.itemState(item), edited, "Edit Shape")); }), QString());
        QJsonObject renamed = history.categoryState(cat);
        renamed.insert("name", "Network core");
        QCOMPARE(step([&] { history.submit(new LibraryCommand(LibraryCommand::Category, cat, history.categoryState(cat), renamed, "Rename")); }), QString());
        QJsonObject pasted = history.categoryState(cat);
        pasted.insert("id", cat2);
        QJsonArray items;
        for (const QJsonValue& v : pasted.value("items").toArray()) {
            QJsonObject o = v.toObject();
            o.insert("id", uid());
            items.append(o);
        }
        pasted.insert("items", items);
        pasted.insert("name", "Network core (copy)");
        QCOMPARE(step([&] { history.submit(new LibraryCommand(LibraryCommand::Category, cat2, {}, pasted, "Paste")); }), QString());
        QCOMPARE(step([&] { history.submit(new LibraryCommand(LibraryCommand::Item, item, history.itemState(item), {}, "Delete Shape")); }), QString());
        QCOMPARE(step([&] { history.submit(new LibraryCommand(LibraryCommand::Category, cat, history.categoryState(cat), {}, "Delete Category")); }), QString());
        QCOMPARE(history.stack()->count(), 7);
        const QJsonObject finalCat2 = history.categoryState(cat2);

        for (int round = 0; round < 2; ++round) {
            for (int i = 7; i > 0; --i)
                QVERIFY2(step([&] { history.undo(); }).isEmpty(), qPrintable(lastStatus));
            QVERIFY(lib.category(cat) == nullptr && lib.category(cat2) == nullptr);
            for (auto c = initialLibrary.begin(); c != initialLibrary.end(); ++c)
                QCOMPARE(history.categoryState(c.key()), c.value().toObject());
            for (int i = 0; i < 7; ++i)
                QVERIFY2(step([&] { history.redo(); }).isEmpty(), qPrintable(lastStatus));
            QCOMPARE(history.categoryState(cat2), finalCat2);
        }
        // Undo back to "Edit Shape" done: the item has the edited values.
        for (int i = 0; i < 4; ++i)
            QVERIFY2(step([&] { history.undo(); }).isEmpty(), qPrintable(lastStatus));
        QCOMPARE(lib.item(item)->name, QStringLiteral("Core router"));
        QCOMPARE(lib.category(cat)->name, QStringLiteral("Mine"));

        // One client per user: a second client cannot log in as this user while
        // it is connected (so nobody else can change this personal library).
        const auto second = AuthClient::loginBlocking(QUrl(qEnvironmentVariable("VISIO_E2E_URL")), user,
                                                      QStringLiteral("e2e-password-123"), false);
        QVERIFY(!second.ok);
        QCOMPARE(second.code, QStringLiteral("ALREADY_CONNECTED"));
        QVERIFY(sync.isConnected());

        // Clean up what this test created.
        sync.sendLibraryOp(QJsonObject{{"action", "CATEGORY_DELETE"}, {"id", cat}});
        QTest::qWait(200);
    }

    // Team Shapes: A's undoable changes reach B; B's later edit blocks A's undo.
    void sharedLibraryUndoAcrossUsers()
    {
        struct LibClient {
            SyncClient sync;
            StencilLibrary personal, shared;
            LibraryHistory history{&personal, &sync};
            QString last;
            explicit LibClient(const QString& user)
            {
                history.setSharedLibrary(&shared);
                QObject::connect(&sync, &SyncClient::libraryReceived, &sync,
                                 [this](const QJsonArray& cats, const QString& scope) {
                                     (scope == QLatin1String("shared") ? shared : personal).setFromJson(cats);
                                 });
                QObject::connect(&history, &LibraryHistory::statusMessage, &history,
                                 [this](const QString& m, int) { last = m; });
                bool ready = false;
                QObject::connect(&sync, &SyncClient::initGraph, &sync, [&ready] { ready = true; });
                openAuthenticated(sync, user);
                QTRY_VERIFY_WITH_TIMEOUT(ready, 10000);
                sync.requestLibrary(QStringLiteral("shared"));
            }
            QString step(const std::function<void()>& f)
            {
                last.clear();
                f();
                if (!QTest::qWaitFor([this] { return !last.isEmpty(); }, 10000))
                    return QStringLiteral("timeout");
                return last.startsWith(QStringLiteral("Saved")) ? QString() : last;
            }
        };
        LibClient a(QStringLiteral("E2E_SA_") + uid().left(6));
        LibClient b(QStringLiteral("E2E_SB_") + uid().left(6));
        const QString shared = QStringLiteral("shared");
        const QString cat = uid(), item = uid();
        StencilItem it;
        it.id = item;
        it.name = QStringLiteral("Team router");
        QJsonObject catJson{{"id", cat}, {"name", "Team"}, {"sort_order", 1000}, {"items", QJsonArray{it.toJson()}}};
        QCOMPARE(a.step([&] { a.history.submit(new LibraryCommand(LibraryCommand::Category, cat, {}, catJson, "Publish", shared)); }), QString());
        QTRY_VERIFY_WITH_TIMEOUT(b.shared.item(item) != nullptr, 5000); // B sees it
        QVERIFY(a.personal.category(cat) == nullptr);                   // not in A's own library

        QJsonObject renamed = a.history.itemState(item, shared);
        renamed.insert("name", "Core router");
        QCOMPARE(a.step([&] { a.history.submit(new LibraryCommand(LibraryCommand::Item, item, a.history.itemState(item, shared), renamed, "Rename", shared)); }), QString());
        QTRY_COMPARE_WITH_TIMEOUT(b.shared.item(item)->name, QStringLiteral("Core router"), 5000);
        QCOMPARE(a.step([&] { a.history.undo(); }), QString()); // own undo works
        QTRY_COMPARE_WITH_TIMEOUT(b.shared.item(item)->name, QStringLiteral("Team router"), 5000);
        QCOMPARE(a.step([&] { a.history.redo(); }), QString());

        // B (another user) changes the shared item: A may not undo over it.
        QJsonObject bEdit = b.history.itemState(item, shared);
        QTRY_COMPARE_WITH_TIMEOUT(b.shared.item(item)->name, QStringLiteral("Core router"), 5000);
        bEdit = b.history.itemState(item, shared);
        bEdit.insert("name", "Edited by B");
        QCOMPARE(b.step([&] { b.history.submit(new LibraryCommand(LibraryCommand::Item, item, b.history.itemState(item, shared), bEdit, "B edit", shared)); }), QString());
        QTRY_COMPARE_WITH_TIMEOUT(a.shared.item(item)->name, QStringLiteral("Edited by B"), 5000);
        const int index = a.history.stack()->index();
        QVERIFY(!a.step([&] { a.history.undo(); }).isEmpty());
        QCOMPARE(a.history.stack()->index(), index);
        QTRY_COMPARE_WITH_TIMEOUT(b.shared.item(item)->name, QStringLiteral("Edited by B"), 5000);

        // Clean up the shared catalog.
        a.sync.sendLibraryOp(QJsonObject{{"action", "CATEGORY_DELETE"}, {"id", cat}, {"scope", "shared"}});
        QTRY_VERIFY_WITH_TIMEOUT(b.shared.category(cat) == nullptr, 5000);
    }

    // Editing a shape locks it and its immediate connections for everyone until
    // the edit ends; the save reuses that lock without a gap.
    void editLockCoversShapeAndConnections()
    {
        Client a(QStringLiteral("E2E_EA_") + uid().left(6));
        Client b(QStringLiteral("E2E_EB_") + uid().left(6));
        const QString n1 = uid(), n2 = uid(), n3 = uid(), e1 = uid();
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {nodeRec(n1, 0, 0), nodeRec(n2, 400, 0), nodeRec(n3, 0, 300)}, "Add")), QString());
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {edgeRec(e1, n1, n2)}, "Connect")), QString());
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.edge(e1) != nullptr, 5000);

        // A opens an edit on n1: n1 + its connector e1 are locked; n2's shape body
        // too? No: only n1 and its immediate connections (e1).
        EditLock lockA(&a.scene, &a.sync);
        QString why;
        QVERIFY2(lockA.acquire({n1}, &why), qPrintable(why));
        QCOMPARE(lockA.ids(), SyncClient::sortedUnique({n1, e1}));
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.node(n1)->isLockedByOther(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.edge(e1)->isLockedByOther(), 5000);
        QCOMPARE(b.scene.node(n1)->lockedBy(), a.sync.userId());
        QVERIFY(!b.scene.node(n3)->isLockedByOther()); // unrelated shape stays free

        // B cannot start editing n1, nor the connector (which needs n1 too).
        EditLock lockB(&b.scene, &b.sync);
        QVERIFY(!lockB.acquire({n1}, &why));
        QVERIFY2(why.contains(a.sync.userId()), qPrintable(why));
        QVERIFY(!lockB.acquire({e1}, &why));
        // B's direct property change on n1 is refused as well.
        QVERIFY(!b.submit(new PropertyCommand(&b.scene, n1, {{"label", "n"}}, {{"label", "B"}}, "Rename")).isEmpty());

        // A saves: the command adopts the edit lock, then releases everything.
        QCOMPARE(a.run([&] {
            a.coord.submit(std::make_unique<PropertyCommand>(&a.scene, n1, QJsonObject{{"label", "n"}},
                                                             QJsonObject{{"label", "core"}}, "Rename"),
                           lockA.takeIds());
        }), QString());
        QTRY_COMPARE_WITH_TIMEOUT(b.props(n1).value("label"), QJsonValue("core"), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!b.scene.node(n1)->isLockedByOther(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!b.scene.edge(e1)->isLockedByOther(), 5000);
        QVERIFY(!a.scene.node(n1)->hasLocalLock());

        // Cancel path: B edits the connector (locks e1 + n1 + n2), then cancels.
        {
            EditLock lockC(&b.scene, &b.sync);
            QVERIFY2(lockC.acquire({e1}, &why), qPrintable(why));
            QCOMPARE(lockC.ids(), SyncClient::sortedUnique({e1, n1, n2}));
            QTRY_VERIFY_WITH_TIMEOUT(a.scene.node(n2)->isLockedByOther(), 5000);
        } // destructor = cancel
        QTRY_VERIFY_WITH_TIMEOUT(!a.scene.node(n2)->isLockedByOther(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!a.scene.edge(e1)->isLockedByOther(), 5000);

        // The rename is a normal undoable step.
        QCOMPARE(a.undo(), QString());
        QTRY_COMPARE_WITH_TIMEOUT(b.props(n1).value("label"), QJsonValue("n"), 5000);
    }

    // Credentials login: no graph data without a valid session of that very user.
    void connectionRequiresLogin()
    {
        const QUrl server(qEnvironmentVariable("VISIO_E2E_URL"));
        const QString user = QStringLiteral("E2E_L_") + uid().left(6);
        const auto bad = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), false);
        QVERIFY(!bad.ok);
        QCOMPARE(bad.code, QStringLiteral("INVALID_CREDENTIALS")); // no such account yet

        SyncClient sync;
        bool gotGraph = false;
        QString authReason;
        QObject::connect(&sync, &SyncClient::initGraph, &sync, [&gotGraph] { gotGraph = true; });
        QObject::connect(&sync, &SyncClient::authenticationRequired, &sync,
                         [&authReason](const QString& r) { authReason = r; });
        sync.open(server, user, QStringLiteral("forged-token"));
        QTRY_VERIFY_WITH_TIMEOUT(!authReason.isEmpty(), 5000);
        QVERIFY(!gotGraph);
        QTest::qWait(1500); // no reconnect loop with the rejected token
        QVERIFY(!sync.isConnected());

        const auto ok = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), true);
        QVERIFY2(ok.ok, qPrintable(ok.message));
        const auto wrong = AuthClient::loginBlocking(server, user, QStringLiteral("not-the-password"), false);
        QCOMPARE(wrong.code, QStringLiteral("INVALID_CREDENTIALS"));
        // A second client logs in before the first one connects ...
        const auto secondLogin = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), false);
        QVERIFY2(secondLogin.ok, qPrintable(secondLogin.message));
        authReason.clear();
        sync.open(server, user, ok.token);
        QTRY_VERIFY_WITH_TIMEOUT(gotGraph, 10000);
        QVERIFY(authReason.isEmpty());

        // ... but cannot connect while the first one is: one client per user.
        SyncClient second;
        bool secondGraph = false;
        QString secondReason;
        QObject::connect(&second, &SyncClient::initGraph, &second, [&secondGraph] { secondGraph = true; });
        QObject::connect(&second, &SyncClient::authenticationRequired, &second,
                         [&secondReason](const QString& r) { secondReason = r; });
        second.open(server, user, secondLogin.token);
        QTRY_VERIFY_WITH_TIMEOUT(!secondReason.isEmpty(), 5000);
        QVERIFY2(secondReason.contains(QLatin1String("already logged in")), qPrintable(secondReason));
        QVERIFY(!secondGraph);
        QTest::qWait(1500);
        QVERIFY(!second.isConnected()); // no reconnect loop
        QVERIFY(sync.isConnected());    // the first client is unaffected
    }

    // File > Import of a large table is ONE undoable step for everyone, also
    // beyond 1000 objects (the server's per-message id limit was raised for it).
    void largeImportUndoRedo()
    {
        Client a(QStringLiteral("E2E_A_") + uid().left(6));
        Client b(QStringLiteral("E2E_B_") + uid().left(6));
        const QString tag = uid().left(6);
        QByteArray csv = "label,type,vendor,from,to\n";
        for (int i = 0; i < 1100; ++i)
            csv += QStringLiteral("imp-%1-%2,switch,Arista,,\n").arg(tag).arg(i).toUtf8();
        for (int i = 0; i < 100; ++i)
            csv += QStringLiteral("link-%1,,,imp-%2-%3,imp-%2-%4\n").arg(i).arg(tag).arg(i).arg(i + 1).toUtf8();
        io::ImportedDiagram imported;
        QString err;
        QVERIFY2(io::parseCsv(csv, &imported, &err), qPrintable(err));
        QCOMPARE(imported.records.size(), 1200);
        const QString first = imported.records.first().id, last = imported.records.last().id;

        QElapsedTimer t;
        t.start();
        QCOMPARE(a.run([&] { a.coord.submit(std::make_unique<CreateObjectsCommand>(&a.scene, imported.records, "Import")); },
                       180000),
                 QString());
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.edge(last) != nullptr, 30000);
        qInfo("import of 1200 objects: %lld ms", t.elapsed());
        QVERIFY(b.scene.node(first));

        t.restart();
        QCOMPARE(a.undo(180000), QString()); // locks + deletes all 1200 at once
        QTRY_VERIFY_WITH_TIMEOUT(!b.scene.containsObject(first) && !b.scene.containsObject(last), 30000);
        qInfo("undo of the import: %lld ms", t.elapsed());
        QCOMPARE(a.redo(180000), QString());
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.edge(last) != nullptr, 30000);
        QCOMPARE(a.undo(180000), QString()); // leave the shared test database clean
    }

    // Home > Connect Shapes: two selected shapes far apart are connected without
    // dragging; the other user receives the connector (left shape = source).
    void connectSelectedShapes()
    {
        Client a(QStringLiteral("E2E_A_") + uid().left(6));
        const QString left = uid(), right = uid();
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {nodeRec(left, 0, 0), nodeRec(right, 9000, 3000)}, "Add")),
                 QString());

        const QUrl server(qEnvironmentVariable("VISIO_E2E_URL"));
        const QString user = QStringLiteral("E2E_W_") + uid().left(6);
        const auto login = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), true);
        QVERIFY2(login.ok, qPrintable(login.message));
        MainWindow w;
        w.show();
        w.connectTo(server, user, login.token);
        QTRY_VERIFY_WITH_TIMEOUT(w.scene()->node(left) && w.scene()->node(right), 10000);
        w.scene()->node(right)->setSelected(true); // selection order must not matter
        w.scene()->node(left)->setSelected(true);
        QCoreApplication::processEvents();
        w.connectSelectedShapes();
        QString edgeId;
        QTRY_VERIFY_WITH_TIMEOUT(!(edgeId = [&] {
                                      for (VisioEdgeItem* e : a.scene.allEdges())
                                          if (e->endpoints().sourceNodeId == left && e->endpoints().targetNodeId == right)
                                              return e->id();
                                      return QString();
                                  }()).isEmpty(),
                                 10000);
        const VisioEdgeItem* e = a.scene.edge(edgeId);
        QCOMPARE(e->endpoints().sourcePort, QString("EAST")); // right shape is mostly to the right
        QCOMPARE(e->endpoints().targetPort, QString("WEST"));
    }

    // Team-wide validation rules: shared live, and undo never overwrites a newer edit.
    void sharedRulesUndoAcrossUsers()
    {
        Client a(QStringLiteral("E2E_RA_") + uid().left(6));
        Client b(QStringLiteral("E2E_RB_") + uid().left(6));
        RuleSet ra, rb;
        QObject::connect(&a.sync, &SyncClient::rulesReceived, &ra, &RuleSet::setFromJson);
        QObject::connect(&b.sync, &SyncClient::rulesReceived, &rb, &RuleSet::setFromJson);
        a.sync.requestRules();
        b.sync.requestRules();
        QTRY_VERIFY_WITH_TIMEOUT(ra.loaded() && rb.loaded(), 5000);
        RuleHistory ha(&ra, &a.sync), hb(&rb, &b.sync);
        QString lastA, lastB;
        QObject::connect(&ha, &RuleHistory::statusMessage, &ha, [&lastA](const QString& m, int) { lastA = m; });
        QObject::connect(&hb, &RuleHistory::statusMessage, &hb, [&lastB](const QString& m, int) { lastB = m; });

        ValidationRule r;
        r.id = uid();
        r.name = QStringLiteral("VLAN required ") + r.id.left(4);
        r.kind = QStringLiteral("link_required");
        r.severity = QStringLiteral("error");
        r.params = QJsonObject{{"property", "vlan"}};
        ha.submit(new RuleCommand(r.id, {}, r.toJson(), "Add rule"));
        QTRY_VERIFY_WITH_TIMEOUT(rb.rule(r.id) != nullptr, 5000); // B sees A's rule
        QTRY_VERIFY(ha.canUndo());

        // B disables it; A's undo (delete) must now be refused.
        ValidationRule off = *rb.rule(r.id);
        off.enabled = false;
        hb.submit(new RuleCommand(r.id, rb.rule(r.id)->toJson(), off.toJson(), "Disable"));
        QTRY_VERIFY_WITH_TIMEOUT(ra.rule(r.id) && !ra.rule(r.id)->enabled, 5000);
        QTRY_VERIFY(!hb.busy());
        ha.undo();
        QVERIFY2(lastA.contains("Not saved"), qPrintable(lastA));
        QVERIFY(ra.rule(r.id) != nullptr);

        // B undoes the disable; now A's undo works and removes the rule for everyone.
        hb.undo();
        QTRY_VERIFY_WITH_TIMEOUT(ra.rule(r.id) && ra.rule(r.id)->enabled, 5000);
        QTRY_VERIFY(!hb.busy());
        ha.undo();
        QTRY_VERIFY_WITH_TIMEOUT(rb.rule(r.id) == nullptr, 5000);
        QTRY_VERIFY(ha.canRedo());
        ha.redo(); // and back (re-created with the same id)
        QTRY_VERIFY_WITH_TIMEOUT(rb.rule(r.id) != nullptr, 5000);
        QTRY_VERIFY(!ha.busy());
        ha.undo(); // leave the shared database clean
        QTRY_VERIFY_WITH_TIMEOUT(rb.rule(r.id) == nullptr, 5000);
    }
    // Copy / Paste / Duplicate / Cut, Group / Ungroup and a multi-shape mouse drag in
    // the real window; B checks what the server stored. Every step is one undo step.
    // Dragging a shape into a container with the mouse, and out again (v1.13).
    void mouseDropIntoAndOutOfContainer()
    {
        const QUrl server(qEnvironmentVariable("VISIO_E2E_URL"));
        const QString user = QStringLiteral("E2E_R_") + uid().left(6);
        const auto login = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), true);
        QVERIFY2(login.ok, qPrintable(login.message));
        Client b(QStringLiteral("E2E_RB_") + uid().left(6));
        Client maker(QStringLiteral("E2E_RM_") + uid().left(6));

        const QString box = uid(), n1 = uid();
        const int X = 60000 + QRandomGenerator::global()->bounded(1000) * 20;
        ObjectRecord boxRec = nodeRec(box, X, 0);
        boxRec.objectType = kTypeContainer;
        boxRec.properties.insert("width", 400);
        boxRec.properties.insert("height", 300);
        QCOMPARE(maker.submit(new CreateObjectsCommand(&maker.scene, {boxRec, nodeRec(n1, X + 600, 100)}, "Add")),
                 QString());

        MainWindow w;
        w.resize(1400, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.connectTo(server, user, login.token);
        VisioScene* scene = w.scene();
        QTRY_VERIFY_WITH_TIMEOUT(scene->node(n1) != nullptr && scene->node(box) != nullptr, 10000);
        auto* coord = w.findChild<UndoCoordinator*>();
        auto* stack = w.findChild<QUndoStack*>();
        auto* view = w.findChild<CanvasView*>();
        QVERIFY(coord && stack && view);
        auto waitIdle = [&] { QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy(), 15000); QTest::qWait(100); };
        view->zoomToRect(QRectF(X - 100, -200, 1000, 600));
        QTest::qWait(100);
        auto* vp = view->viewport();
        auto send = [&](QEvent::Type type, const QPointF& scenePos, Qt::MouseButtons buttons) {
            const QPoint pos = view->mapFromScene(scenePos);
            QMouseEvent ev(type, QPointF(pos), QPointF(vp->mapToGlobal(pos)), Qt::LeftButton, buttons, Qt::NoModifier);
            QApplication::sendEvent(vp, &ev);
        };
        auto drag = [&](const QString& id, const QPointF& delta) {
            scene->clearSelection();
            QTest::qWait(20);
            const QPointF grab = scene->node(id)->bodySceneRect().center();
            send(QEvent::MouseButtonPress, grab, Qt::LeftButton);
            QTest::qWait(400); // LOCK_ACK
            for (int i = 1; i <= 5; ++i) {
                send(QEvent::MouseMove, grab + delta * (i / 5.0), Qt::LeftButton);
                QTest::qWait(60);
            }
            send(QEvent::MouseButtonRelease, grab + delta, Qt::NoButton);
        };
        auto bParent = [&] { return b.scene.node(n1) ? b.scene.node(n1)->parentObjectId() : QString("<missing>"); };

        // Into the box: one "Move into Container" step; the shape stays where it was dropped.
        const int depth0 = stack->count();
        drag(n1, QPointF(-500, 0)); // centre lands at x ~ X + 160, inside the box
        QTRY_VERIFY_WITH_TIMEOUT(stack->count() == depth0 + 1, 10000);
        waitIdle();
        QCOMPARE(stack->text(stack->count() - 1), QStringLiteral("Move into Container"));
        QCOMPARE(scene->node(n1)->parentObjectId(), box);
        QTRY_COMPARE_WITH_TIMEOUT(bParent(), box, 5000);
        const QPointF dropped = scene->node(n1)->scenePos();
        QTRY_COMPARE_WITH_TIMEOUT(b.scene.node(n1)->scenePos(), dropped, 5000);
        QVERIFY(qAbs(dropped.x() - (X + 100)) < 25); // snapping may shift it a little

        // Moving inside the box keeps the parent: a plain move step.
        drag(n1, QPointF(40, 40));
        QTRY_VERIFY_WITH_TIMEOUT(stack->count() == depth0 + 2, 10000);
        waitIdle();
        QVERIFY(stack->text(stack->count() - 1) != QStringLiteral("Move into Container"));
        QCOMPARE(scene->node(n1)->parentObjectId(), box);

        // Out again onto the empty page: top level, with its own page.
        drag(n1, QPointF(0, 500));
        QTRY_VERIFY_WITH_TIMEOUT(stack->count() == depth0 + 3, 10000);
        waitIdle();
        QCOMPARE(scene->node(n1)->parentObjectId(), QString());
        QTRY_COMPARE_WITH_TIMEOUT(bParent(), QString(), 5000);
        QCOMPARE(scene->node(n1)->properties().value(kPageKey).toString(), scene->currentPage());

        // Undo all three: back at the start, at the top level, everywhere.
        for (int i = 0; i < 3; ++i) {
            coord->requestUndo();
            waitIdle();
        }
        QCOMPARE(stack->index(), depth0);
        QTRY_COMPARE_WITH_TIMEOUT(bParent(), QString(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(b.props(n1).value("x"), QJsonValue(X + 600), 5000);
        QCOMPARE(scene->node(n1)->scenePos(), QPointF(X + 600, 100));
    }

    void clipboardGroupsAndMultiDrag()
    {
        const QUrl server(qEnvironmentVariable("VISIO_E2E_URL"));
        const QString user = QStringLiteral("E2E_W_") + uid().left(6);
        const auto login = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), true);
        QVERIFY2(login.ok, qPrintable(login.message));
        Client b(QStringLiteral("E2E_WB_") + uid().left(6));
        Client maker(QStringLiteral("E2E_WM_") + uid().left(6));

        // Three shapes far away from anything else, two of them connected.
        const QString n1 = uid(), n2 = uid(), n3 = uid(), e1 = uid();
        const int X = 20000 + QRandomGenerator::global()->bounded(1000) * 20;
        QCOMPARE(maker.submit(new CreateObjectsCommand(&maker.scene,
                                                       {nodeRec(n1, X, 0), nodeRec(n2, X + 200, 0),
                                                        nodeRec(n3, X + 400, 0), edgeRec(e1, n1, n2)},
                                                       "Add")),
                 QString());

        MainWindow w;
        w.resize(1400, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.connectTo(server, user, login.token);
        VisioScene* scene = w.scene();
        struct WindowView { // for AGREE(): what the window shows
            VisioScene* s;
            QJsonObject props(const QString& id) const { return s->currentProperties(id); }
        } a{scene};
        QTRY_VERIFY_WITH_TIMEOUT(scene->node(n3) != nullptr, 10000);
        auto* coord = w.findChild<UndoCoordinator*>();
        auto* stack = w.findChild<QUndoStack*>();
        QVERIFY(coord && stack);
        auto waitIdle = [&] { QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy(), 15000); QTest::qWait(100); };
        auto undo = [&] { coord->requestUndo(); waitIdle(); };
        auto redo = [&] { coord->requestRedo(); waitIdle(); };
        auto select = [&](const QStringList& ids) {
            scene->clearSelection();
            for (const QString& id : ids) {
                if (VisioNodeItem* n = scene->node(id))
                    n->setSelected(true);
                else if (VisioEdgeItem* e = scene->edge(id))
                    e->setSelected(true);
            }
            QTest::qWait(20); // group selection runs once per event-loop pass
        };
        auto nodesAt = [](VisioScene& s, qreal x0, qreal x1) {
            int count = 0;
            for (const VisioNodeItem* n : s.allNodes()) {
                const qreal x = n->properties().value("x").toDouble();
                if (x >= x0 && x <= x1)
                    ++count;
            }
            return count;
        };

        // ---- Copy n1 + n2 (+ their connector) and paste: B sees 2 new shapes + 1 connector.
        const int nodesBefore = int(b.scene.allNodes().size());
        const int edgesBefore = int(b.scene.allEdges().size());
        select({n1, n2});
        w.copySelection();
        QVERIFY(QApplication::clipboard()->mimeData()->hasFormat(kClipMime));
        const int depth0 = stack->count();
        w.pasteClipboard();
        waitIdle();
        QCOMPARE(stack->count(), depth0 + 1);
        QTRY_COMPARE_WITH_TIMEOUT(int(b.scene.allNodes().size()), nodesBefore + 2, 5000);
        QCOMPARE(int(b.scene.allEdges().size()), edgesBefore + 1);
        // The pasted objects are selected (the originals are not).
        QTRY_COMPARE(scene->selectedNodes().size(), 2);
        QVERIFY(!scene->node(n1)->isSelected());
        QCOMPARE(scene->selectedEdges().size(), 1);
        undo(); // removes the pasted copies everywhere
        QTRY_COMPARE_WITH_TIMEOUT(int(b.scene.allNodes().size()), nodesBefore, 5000);
        QCOMPARE(int(b.scene.allEdges().size()), edgesBefore);
        redo();
        QTRY_COMPARE_WITH_TIMEOUT(int(b.scene.allNodes().size()), nodesBefore + 2, 5000);
        undo();

        // ---- Duplicate n3: one grid square down-right, no clipboard involved.
        select({n3});
        w.duplicateSelection();
        waitIdle();
        QTRY_COMPARE_WITH_TIMEOUT(int(b.scene.allNodes().size()), nodesBefore + 1, 5000);
        QCOMPARE(nodesAt(b.scene, X + 420, X + 420), 1); // x + 20
        undo();
        QTRY_COMPARE_WITH_TIMEOUT(int(b.scene.allNodes().size()), nodesBefore, 5000);

        // ---- Group n1, n2, n3: B sees the same group id on all of them.
        select({n1, n2, n3});
        w.groupSelection();
        waitIdle();
        QTRY_VERIFY_WITH_TIMEOUT(!clip::outermostGroup(b.props(n3)).isEmpty(), 5000);
        const QString g = clip::outermostGroup(b.props(n1));
        QCOMPARE(clip::outermostGroup(b.props(n2)), g);
        QCOMPARE(clip::outermostGroup(b.props(n3)), g);
        // Selecting one member selects the group.
        select({n2});
        QTRY_COMPARE(scene->selectedNodes().size(), 3);

        // ---- Drag n1 with the mouse: the whole group moves; one undo step puts it back.
        auto* view = w.findChild<CanvasView*>();
        QVERIFY(view);
        view->zoomToRect(QRectF(X - 100, -200, 900, 500));
        QTest::qWait(100);
        scene->clearSelection();
        QTest::qWait(20);
        auto* vp = view->viewport();
        auto send = [&](QEvent::Type type, const QPointF& scenePos, Qt::MouseButtons buttons) {
            const QPoint pos = view->mapFromScene(scenePos);
            QMouseEvent ev(type, QPointF(pos), QPointF(vp->mapToGlobal(pos)), Qt::LeftButton, buttons, Qt::NoModifier);
            QApplication::sendEvent(vp, &ev);
        };
        const QPointF grab = scene->node(n1)->bodySceneRect().center();
        send(QEvent::MouseButtonPress, grab, Qt::LeftButton);
        QTest::qWait(400); // LOCK_ACK for the whole group
        for (int i = 1; i <= 5; ++i) {
            send(QEvent::MouseMove, grab + QPointF(i * 20, i * 40), Qt::LeftButton);
            QTest::qWait(60);
        }
        send(QEvent::MouseButtonRelease, grab + QPointF(100, 200), Qt::NoButton);
        // The move becomes an undo step once the server confirmed every shape.
        QTRY_VERIFY_WITH_TIMEOUT(stack->index() > 0 && stack->text(stack->index() - 1).startsWith("Move 3"), 10000);
        waitIdle();
        AGREE(n1, "x", X + 100);
        AGREE(n1, "y", 200);
        AGREE(n2, "x", X + 300); // followers keep their offsets
        AGREE(n3, "x", X + 500);
        AGREE(n3, "y", 200);
        QVERIFY2(stack->text(stack->index() - 1).startsWith("Move 3"), qPrintable(stack->text(stack->index() - 1)));
        undo(); // one step: all three back
        AGREE(n1, "x", X);
        AGREE(n2, "x", X + 200);
        AGREE(n3, "y", 0);
        redo();
        AGREE(n3, "x", X + 500);
        undo();

        // ---- Ungroup, then undo the ungroup (group back), then undo the group.
        select({n1, n2, n3});
        w.ungroupSelection();
        waitIdle();
        QTRY_VERIFY_WITH_TIMEOUT(clip::outermostGroup(b.props(n1)).isEmpty(), 5000);
        undo();
        QTRY_COMPARE_WITH_TIMEOUT(clip::outermostGroup(b.props(n1)), g, 5000);
        undo(); // the Group step
        QTRY_VERIFY_WITH_TIMEOUT(clip::outermostGroup(b.props(n2)).isEmpty(), 5000);

        // ---- Cut n3: copied and deleted in one step; paste brings a copy back.
        select({n3});
        w.cutSelection();
        waitIdle();
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.node(n3) == nullptr, 5000);
        w.pasteClipboard();
        waitIdle();
        QTRY_COMPARE_WITH_TIMEOUT(int(b.scene.allNodes().size()), nodesBefore, 5000); // n3 gone, copy added
        undo(); // paste
        undo(); // cut
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.node(n3) != nullptr, 5000);
    }
    // Pages: add / rename / reorder / delete with objects, undone and redone; B sees
    // every step; B's rename blocks A's undo of the page (rule 3).
    void pagesUndoAcrossUsers()
    {
        Client a(QStringLiteral("E2E_PA_") + uid().left(6));
        Client b(QStringLiteral("E2E_PB_") + uid().left(6));
        PageSet pa, pb;
        a.scene.setPages(&pa);
        b.scene.setPages(&pb);
        QObject::connect(&a.sync, &SyncClient::pagesReceived, &pa, &PageSet::setFromJson);
        QObject::connect(&b.sync, &SyncClient::pagesReceived, &pb, &PageSet::setFromJson);
        a.sync.requestPages();
        b.sync.requestPages();
        QTRY_VERIFY_WITH_TIMEOUT(pa.loaded() && pb.loaded(), 5000);

        // 1. a new page
        Page page;
        page.id = uid();
        page.name = QStringLiteral("E2E ") + page.id.left(4);
        page.sortOrder = pa.nextSortOrder();
        QCOMPARE(a.submit(new PageCommand(&a.scene, &pa, {{page.id, {}, page.toJson()}}, "New Page")), QString());
        QTRY_VERIFY_WITH_TIMEOUT(pb.page(page.id) != nullptr, 5000);
        // 2. objects on it (created while it is the current page) + a link
        a.scene.setCurrentPage(page.id);
        const QString n1 = uid(), n2 = uid(), e1 = uid();
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {nodeRec(n1, 0, 0), nodeRec(n2, 300, 0), edgeRec(e1, n1, n2)},
                                                   "Add")),
                 QString());
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.edge(e1) != nullptr, 5000);
        QCOMPARE(b.props(n1).value("page").toString(), page.id); // stamped with A's current page
        QCOMPARE(b.scene.pageOfObject(e1), page.id);
        // 3. rename it
        Page renamed = *pa.page(page.id);
        renamed.name += QStringLiteral(" (core)");
        QCOMPARE(a.submit(new PageCommand(&a.scene, &pa, {{page.id, pa.page(page.id)->toJson(), renamed.toJson()}},
                                          "Rename")),
                 QString());
        QTRY_COMPARE_WITH_TIMEOUT(pb.nameOf(page.id), renamed.name, 5000);
        // 4. delete the page with its 3 objects
        auto* del = new DeletePageCommand(&a.scene, &pa, page.id, "Delete Page");
        QCOMPARE(del->objectCount(), 3);
        QCOMPARE(a.submit(del), QString());
        QTRY_VERIFY_WITH_TIMEOUT(pb.page(page.id) == nullptr, 5000);
        QVERIFY(b.scene.node(n1) == nullptr && b.scene.edge(e1) == nullptr);
        QVERIFY(a.scene.currentPage() != page.id); // A fell back to the first page

        // Undo the delete: page and objects come back (same ids); redo; undo again.
        QVERIFY2(a.undo().isEmpty(), qPrintable(a.lastAbort));
        QTRY_VERIFY_WITH_TIMEOUT(pb.page(page.id) != nullptr && b.scene.edge(e1) != nullptr, 5000);
        QCOMPARE(pb.nameOf(page.id), renamed.name);
        QCOMPARE(b.props(n2).value("page").toString(), page.id);
        QVERIFY2(a.redo().isEmpty(), qPrintable(a.lastAbort));
        QTRY_VERIFY_WITH_TIMEOUT(pb.page(page.id) == nullptr && b.scene.node(n2) == nullptr, 5000);
        QVERIFY2(a.undo().isEmpty(), qPrintable(a.lastAbort));
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.node(n2) != nullptr, 5000);

        // Undo the rename, then B renames the page: A's next undo (the objects) still
        // works, but undoing the page's creation is refused (B's newer edit).
        QVERIFY2(a.undo().isEmpty(), qPrintable(a.lastAbort)); // rename
        QTRY_COMPARE_WITH_TIMEOUT(pb.nameOf(page.id), page.name, 5000);
        Page byB = *pb.page(page.id);
        byB.name = QStringLiteral("Renamed by B");
        bool done = false;
        b.sync.sendPageOp(QJsonObject{{"action", "PAGE_UPSERT"}, {"page", byB.toJson()},
                                      {"expected_version", byB.version}},
                          &b.coord, [&done](const SyncClient::OpResult& r) { done = r.success; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(pa.nameOf(page.id), QString("Renamed by B"), 5000);
        QVERIFY2(a.undo().isEmpty(), qPrintable(a.lastAbort)); // the objects
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.node(n1) == nullptr, 5000);
        QVERIFY(!a.undo().isEmpty()); // the page: refused
        QVERIFY2(a.lastAbort.contains("another user"), qPrintable(a.lastAbort));
        QVERIFY(pb.page(page.id) != nullptr);

        // Clean up the shared database: delete the (now empty) page as B.
        auto* cleanup = new DeletePageCommand(&b.scene, &pb, page.id, "Delete Page");
        QCOMPARE(b.submit(cleanup), QString());
        QTRY_VERIFY_WITH_TIMEOUT(pa.page(page.id) == nullptr, 5000);
    }
    // Direct editing in the real window, each step saved and undoable; B checks the server.
    void directEditingInTheWindow()
    {
        const QUrl server(qEnvironmentVariable("VISIO_E2E_URL"));
        const QString user = QStringLiteral("E2E_D_") + uid().left(6);
        const auto login = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), true);
        QVERIFY2(login.ok, qPrintable(login.message));
        Client b(QStringLiteral("E2E_DB_") + uid().left(6));
        const QString n1 = uid(), n2 = uid(), n3 = uid(), e1 = uid();
        const int X = 40000 + QRandomGenerator::global()->bounded(1000) * 20;
        ObjectRecord link = edgeRec(e1, n1, n2);
        link.properties.insert("data", QJsonObject{{"vlan", "42"}});
        QCOMPARE(b.submit(new CreateObjectsCommand(&b.scene, {nodeRec(n1, X, 0), nodeRec(n2, X + 400, 300),
                                                              nodeRec(n3, X, 500), link},
                                                   "Add")),
                 QString());

        MainWindow w;
        w.resize(1400, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.activateWindow();
        w.connectTo(server, user, login.token);
        VisioScene* scene = w.scene();
        QTRY_VERIFY_WITH_TIMEOUT(scene->edge(e1) != nullptr, 10000);
        auto* coord = w.findChild<UndoCoordinator*>();
        auto* stack = w.findChild<QUndoStack*>();
        auto* view = w.findChild<CanvasView*>();
        QVERIFY(coord && stack && view);
        view->setZoom(1.0);
        view->centerOn(X + 250, 300);
        auto* vp = view->viewport();
        auto send = [&](QEvent::Type type, const QPointF& at, Qt::MouseButtons buttons, Qt::KeyboardModifiers mods = {}) {
            const QPoint p = view->mapFromScene(at);
            QMouseEvent ev(type, QPointF(p), QPointF(vp->mapToGlobal(p)), Qt::LeftButton, buttons, mods);
            QApplication::sendEvent(vp, &ev);
        };
        auto dragTo = [&](const QPointF& from, const QPointF& to, Qt::KeyboardModifiers mods = {}, int lockWait = 0) {
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, mods);
            if (lockWait)
                QTest::qWait(lockWait);
            for (int i = 1; i <= 4; ++i) {
                send(QEvent::MouseMove, from + (to - from) * i / 4.0, Qt::LeftButton, mods);
                QTest::qWait(60);
            }
            send(QEvent::MouseButtonRelease, to, Qt::NoButton, mods);
        };
        auto selectOnly = [&](QGraphicsItem* item) {
            scene->clearSelection();
            item->setSelected(true);
            QTest::qWait(30);
        };
        auto stepDone = [&](const QString& text) {
            QTRY_VERIFY_WITH_TIMEOUT(stack->index() > 0 && stack->text(stack->index() - 1) == text && !coord->isBusy(),
                                     10000);
            QTest::qWait(100);
        };
        auto undo = [&] { coord->requestUndo(); QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy(), 10000); QTest::qWait(100); };

        // ---- Resize by the bottom-right handle.
        selectOnly(scene->node(n1));
        dragTo(QPointF(X + 120, 70), QPointF(X + 200, 100), {}, 400);
        stepDone("Resize");
        QTRY_COMPARE_WITH_TIMEOUT(b.props(n1).value("width").toInt(), 200, 5000);
        QCOMPARE(b.props(n1).value("height").toInt(), 100);
        QCOMPARE(b.props(n1).value("x").toInt(), X); // the top-left corner stayed
        undo();
        QTRY_COMPARE_WITH_TIMEOUT(b.props(n1).value("width").toInt(), 120, 5000);

        // ---- Arrow key nudge (one grid step).
        selectOnly(scene->node(n3));
        view->setFocus();
        QTest::keyClick(vp, Qt::Key_Right);
        stepDone("Nudge");
        QTRY_COMPARE_WITH_TIMEOUT(b.props(n3).value("x").toInt(), X + 20, 5000);
        undo();
        QTRY_COMPARE_WITH_TIMEOUT(b.props(n3).value("x").toInt(), X, 5000);

        // ---- Text in place: F2-style edit, Esc cancels, typing on the selection replaces.
        w.startInlineEdit(n1);
        QTRY_VERIFY(scene->focusItem() != nullptr);
        QTest::keyClicks(vp, "Core");
        QTest::keyClick(vp, Qt::Key_Return);
        stepDone("Edit Text");
        QTRY_COMPARE_WITH_TIMEOUT(b.props(n1).value("label").toString(), QString("Core"), 5000);
        const int depth = stack->index();
        w.startInlineEdit(n1);
        QTRY_VERIFY(scene->focusItem() != nullptr);
        QTest::keyClicks(vp, "zzz");
        QTest::keyClick(vp, Qt::Key_Escape);
        QTest::qWait(300);
        QCOMPARE(stack->index(), depth); // nothing saved
        QCOMPARE(b.props(n1).value("label").toString(), QString("Core"));
        selectOnly(scene->node(n3));
        view->setFocus();
        QTest::keyClicks(vp, "A"); // typing "A" on the selected shape
        QTRY_VERIFY(scene->focusItem() != nullptr);
        QTest::keyClicks(vp, "ccess");
        QTest::keyClick(vp, Qt::Key_Return);
        stepDone("Edit Text");
        QTRY_COMPARE_WITH_TIMEOUT(b.props(n3).value("label").toString(), QString("Access"), 5000);

        // ---- Re-attach the connector's end from n2 to n3; undo brings the original back.
        selectOnly(scene->edge(e1));
        const QPointF end = scene->edge(e1)->route().last();
        dragTo(end, scene->node(n3)->portScenePos(core::PortSide::North) + QPointF(2, 3));
        stepDone("Reconnect");
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.edge(e1) == nullptr, 5000);
        QString moved;
        for (const VisioEdgeItem* e : b.scene.allEdges())
            if (e->endpoints().sourceNodeId == n1 && e->endpoints().targetNodeId == n3)
                moved = e->id();
        QVERIFY(!moved.isEmpty());
        QCOMPARE(b.props(moved).value("data").toObject().value("vlan").toString(), QString("42")); // data kept
        undo();
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.edge(e1) != nullptr && b.scene.edge(moved) == nullptr, 5000);
        QCOMPARE(b.scene.edge(e1)->endpoints().targetNodeId, n2);

        // ---- Reshape: drag an inner segment of the connector.
        QTRY_VERIFY(scene->edge(e1) != nullptr);
        selectOnly(scene->edge(e1));
        VisioEdgeItem* e = scene->edge(e1);
        QVERIFY2(e->route().size() >= 4, "elbowed route");
        const QPointF handle = e->segmentHandle(1);
        const bool horizontal = std::abs(e->route()[1].y() - e->route()[2].y()) < std::abs(e->route()[1].x() - e->route()[2].x());
        dragTo(handle, handle + (horizontal ? QPointF(0, 60) : QPointF(60, 0)));
        stepDone("Reshape Connector");
        QTRY_VERIFY_WITH_TIMEOUT(!b.props(e1).value("waypoints").toArray().isEmpty(), 5000);
        undo();
        QTRY_VERIFY_WITH_TIMEOUT(b.props(e1).value("waypoints").toArray().isEmpty(), 5000);

        // ---- Ctrl+drag copies n3.
        const int before = int(b.scene.allNodes().size());
        selectOnly(scene->node(n3));
        dragTo(QPointF(X + 60, 530), QPointF(X + 260, 530), Qt::ControlModifier);
        QTRY_COMPARE_WITH_TIMEOUT(int(b.scene.allNodes().size()), before + 1, 5000);
        int copies = 0;
        for (const VisioNodeItem* n : b.scene.allNodes())
            copies += n->properties().value("label").toString() == QLatin1String("Access") &&
                      n->properties().value("x").toInt() == X + 200;
        QCOMPARE(copies, 1);
        undo();
        QTRY_COMPARE_WITH_TIMEOUT(int(b.scene.allNodes().size()), before, 5000);
    }

    // Data Graphics are part of the page: shared with B, undone as one step.
    void dataGraphicsAcrossUsers()
    {
        Client a(QStringLiteral("E2E_GA_") + uid().left(6));
        Client b(QStringLiteral("E2E_GB_") + uid().left(6));
        PageSet pa, pb;
        a.scene.setPages(&pa);
        b.scene.setPages(&pb);
        QObject::connect(&a.sync, &SyncClient::pagesReceived, &pa, &PageSet::setFromJson);
        QObject::connect(&b.sync, &SyncClient::pagesReceived, &pb, &PageSet::setFromJson);
        a.sync.requestPages();
        b.sync.requestPages();
        QTRY_VERIFY_WITH_TIMEOUT(pa.loaded() && pb.loaded(), 5000);
        Page page;
        page.id = uid();
        page.name = QStringLiteral("Graphics ") + page.id.left(4);
        page.sortOrder = pa.nextSortOrder();
        QCOMPARE(a.submit(new PageCommand(&a.scene, &pa, {{page.id, {}, page.toJson()}}, "New Page")), QString());
        a.scene.setCurrentPage(page.id);
        b.scene.setCurrentPage(page.id);
        const QString n1 = uid();
        ObjectRecord rec = nodeRec(n1, 0, 0);
        rec.properties.insert("data", QJsonObject{{"vendor", "Cisco"}, {"ip_address", "10.1.1.1"}});
        QCOMPARE(a.submit(new CreateObjectsCommand(&a.scene, {rec}, "Add")), QString());
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.node(n1) != nullptr, 5000);

        DataGraphics g;
        g.items.append(GraphicItem{GraphicItem::Type::Text, "ip_address", "below", false, {}, 0, 100});
        g.items.append(GraphicItem{GraphicItem::Type::Color, "vendor", "below", false, {{"Cisco", "#2563EB"}}, 0, 100});
        Page withGraphics = *pa.page(page.id);
        withGraphics.graphics = g.toJson();
        QCOMPARE(a.submit(new PageCommand(&a.scene, &pa, {{page.id, pa.page(page.id)->toJson(), withGraphics.toJson()}},
                                          "Data Graphics")),
                 QString());
        // B shows them: the IP under the shape, the vendor's colour.
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.dataGraphicsActive(), 5000);
        const Decoration d = b.scene.decorationFor(b.scene.node(n1)->properties());
        QCOMPARE(d.texts.value(0).text, QString("10.1.1.1"));
        QCOMPARE(d.fill, QColor("#2563EB"));
        QVERIFY2(a.undo().isEmpty(), qPrintable(a.lastAbort));
        QTRY_VERIFY_WITH_TIMEOUT(!b.scene.dataGraphicsActive(), 5000);
        QVERIFY2(a.redo().isEmpty(), qPrintable(a.lastAbort));
        QTRY_VERIFY_WITH_TIMEOUT(b.scene.dataGraphicsActive(), 5000);

        QCOMPARE(a.submit(new DeletePageCommand(&a.scene, &pa, page.id, "Delete Page")), QString()); // clean up
    }

    // Re-Layout of a 300-shape network in the real window: one undo step, B sees
    // Copy / paste of a large network: fast, one undo step, B sees all of it.
    void pasteLargeNetwork()
    {
        const QUrl server(qEnvironmentVariable("VISIO_E2E_URL"));
        const QString user = QStringLiteral("E2E_P_") + uid().left(6);
        const auto login = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), true);
        QVERIFY2(login.ok, qPrintable(login.message));
        Client b(QStringLiteral("E2E_PB_") + uid().left(6));
        PageSet pb;
        b.scene.setPages(&pb);
        QObject::connect(&b.sync, &SyncClient::pagesReceived, &pb, &PageSet::setFromJson);
        b.sync.requestPages();
        QTRY_VERIFY_WITH_TIMEOUT(pb.loaded(), 5000);
        Page page;
        page.id = uid();
        page.name = QStringLiteral("Paste ") + page.id.left(4);
        page.sortOrder = pb.nextSortOrder();
        QCOMPARE(b.submit(new PageCommand(&b.scene, &pb, {{page.id, {}, page.toJson()}}, "New Page")), QString());
        b.scene.setCurrentPage(page.id);
        constexpr int kNodes = 1000;
        QVector<ObjectRecord> recs;
        QStringList ids;
        for (int i = 0; i < kNodes; ++i) {
            ids.append(uid());
            recs.append(nodeRec(ids.last(), (i % 40) * 200, (i / 40) * 160));
        }
        for (int i = 1; i < kNodes; ++i)
            recs.append(edgeRec(uid(), ids[(i - 1) / 4], ids[i]));
        QCOMPARE(b.submit(new CreateObjectsCommand(&b.scene, recs, "Add")), QString());
        const int bBefore = int(b.scene.allNodes().size() + b.scene.allEdges().size());

        MainWindow w;
        w.resize(1400, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.connectTo(server, user, login.token);
        VisioScene* scene = w.scene();
        QTRY_VERIFY_WITH_TIMEOUT(scene->node(ids.last()) != nullptr, 20000);
        auto* pages = w.findChild<PageSet*>();
        QTRY_VERIFY_WITH_TIMEOUT(pages->page(page.id) != nullptr, 5000);
        auto* coord = w.findChild<UndoCoordinator*>();
        auto* stack = w.findChild<QUndoStack*>();
        w.selectObjects(ids, false); // shows that page; connectors between them come along
        QElapsedTimer t;
        t.start();
        w.copySelection();
        qInfo("Copy of %d shapes in %lld ms", kNodes, t.elapsed());
        t.restart();
        w.pasteClipboard();
        QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy() && stack->count() == 1, 60000);
        qInfo("Paste of %d objects confirmed in %lld ms", 2 * kNodes - 1, t.elapsed());
        QCOMPARE(stack->text(0), QString("Paste %1 object(s)").arg(2 * kNodes - 1));
        QTRY_COMPARE_WITH_TIMEOUT(int(scene->selectedItems().size()), 2 * kNodes - 1, 10000); // the copy is selected
        QTRY_COMPARE_WITH_TIMEOUT(int(b.scene.allNodes().size() + b.scene.allEdges().size()),
                                  bBefore + 2 * kNodes - 1, 20000);

        t.restart();
        coord->requestUndo();
        QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy() && stack->index() == 0, 60000);
        qInfo("Undo of the paste confirmed in %lld ms", t.elapsed());
        QTRY_COMPARE_WITH_TIMEOUT(int(b.scene.allNodes().size() + b.scene.allEdges().size()), bBefore, 20000);

        t.restart();
        coord->requestRedo();
        QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy() && stack->index() == 1, 60000);
        qInfo("Redo of the paste confirmed in %lld ms", t.elapsed());
        QTRY_COMPARE_WITH_TIMEOUT(int(b.scene.allNodes().size() + b.scene.allEdges().size()),
                                  bBefore + 2 * kNodes - 1, 20000);

        QCOMPARE(b.submit(new DeletePageCommand(&b.scene, &pb, page.id, "Delete Page")), QString());
    }

    // Links (a property of any shape, two-way pairs): link a router to one on another
    // page, change the partner, remove the link from the other side - each one undo step
    // over every shape involved, seen by another user; following a link is in the view
    // history, not Undo; a deleted partner breaks it, undo heals it.
    void linksAcrossPages()
    {
        const QUrl server(qEnvironmentVariable("VISIO_E2E_URL"));
        const QString user = QStringLiteral("E2E_K_") + uid().left(6);
        const auto login = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), true);
        QVERIFY2(login.ok, qPrintable(login.message));
        Client b(QStringLiteral("E2E_KB_") + uid().left(6));
        PageSet pb;
        b.scene.setPages(&pb);
        QObject::connect(&b.sync, &SyncClient::pagesReceived, &pb, &PageSet::setFromJson);
        b.sync.requestPages();
        QTRY_VERIFY_WITH_TIMEOUT(pb.loaded(), 5000);
        Page page;
        page.id = uid();
        page.name = QStringLiteral("Links ") + page.id.left(4);
        page.sortOrder = pb.nextSortOrder();
        QCOMPARE(b.submit(new PageCommand(&b.scene, &pb, {{page.id, {}, page.toJson()}}, "New Page")), QString());
        const QString here = uid(), there = uid(), spare = uid();
        const int X = 60000 + QRandomGenerator::global()->bounded(1000) * 20;
        ObjectRecord far = nodeRec(there, X, 0);
        far.properties.insert("page", page.id);
        far.properties.insert("label", "Far-RTR");
        ObjectRecord near = nodeRec(here, X, 0);
        near.properties.insert("label", "Near-RTR");
        ObjectRecord other = nodeRec(spare, X + 400, 0);
        other.properties.insert("label", "Spare-RTR");
        QCOMPARE(b.submit(new CreateObjectsCommand(&b.scene, {near, far, other}, "Add")), QString());

        MainWindow w;
        w.resize(1400, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.connectTo(server, user, login.token);
        VisioScene* scene = w.scene();
        QTRY_VERIFY_WITH_TIMEOUT(scene->node(there) && scene->node(here) && scene->node(spare), 10000);
        auto* pages = w.findChild<PageSet*>();
        QTRY_VERIFY_WITH_TIMEOUT(pages->page(page.id) != nullptr, 5000);
        auto* coord = w.findChild<UndoCoordinator*>();
        auto* stack = w.findChild<QUndoStack*>();
        auto* view = w.findChild<CanvasView*>();
        w.selectObjects({here}, true); // the near router's page
        const QString home = scene->currentPage();
        QVERIFY(home != page.id);
        auto settle = [&](int index) {
            QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy() && stack->index() == index, 10000);
            QTest::qWait(100);
        };
        auto bLink = [&](const QString& id) { return b.props(id).value("link_target").toString(); };
        // User B sees the links of the three routers as `n`, `f`, `o` (two-way pairs).
        auto bSees = [&](const QString& n, const QString& f, const QString& o) {
            QTRY_VERIFY_WITH_TIMEOUT(bLink(here) == n && bLink(there) == f && bLink(spare) == o, 5000);
        };

        // ---- Link the near router to the far one: one undo step sets both sides.
        w.setLinkTarget(here, there);
        settle(1);
        QCOMPARE(stack->text(0), QString("Link Near-RTR and Far-RTR"));
        bSees(there, here, QString());
        QCOMPARE(scene->node(there)->linkTarget(), here);
        QCOMPARE(b.props(here).value("shape").toString(), QString("router")); // still a router
        QVERIFY(scene->node(here)->hasLink());
        coord->requestUndo();
        settle(0);
        bSees(QString(), QString(), QString());
        QVERIFY(!scene->node(here)->hasLink() && !scene->node(there)->hasLink());
        coord->requestRedo();
        settle(1);
        bSees(there, here, QString());

        // ---- Follow it: the far page is shown, the target selected; Previous View returns.
        view->setZoom(1.0);
        view->centerOn(X + 60, 40);
        view->markView("here");
        w.followLink(here);
        QCOMPARE(scene->currentPage(), page.id);
        QVERIFY(scene->node(there)->isSelected());
        QCOMPARE(stack->index(), 1); // following is not an edit
        view->goBack();
        QCOMPARE(scene->currentPage(), home);
        QVERIFY(QLineF(view->viewCenter(), QPointF(X + 60, 40)).length() < 3.0);
        w.followLink(there); // and back again from the far side
        QCOMPARE(scene->currentPage(), home);
        QVERIFY(scene->node(here)->isSelected());

        // ---- Change the partner: the far router is released, the spare one links back
        // (three shapes locked together, version-checked); Undo / Redo.
        w.setLinkTarget(here, spare);
        settle(2);
        QCOMPARE(stack->text(1), QString("Change Link of Near-RTR to Spare-RTR"));
        bSees(spare, QString(), here);
        coord->requestUndo();
        settle(1);
        bSees(there, here, QString());
        coord->requestRedo();
        settle(2);
        bSees(spare, QString(), here);

        // ---- Remove the link from the OTHER side: both routers stay, without badges;
        // Undo brings back both sides.
        w.setLinkTarget(spare, QString());
        settle(3);
        QCOMPARE(stack->text(2), QString("Remove Link between Spare-RTR and Near-RTR"));
        bSees(QString(), QString(), QString());
        QVERIFY(!scene->node(here)->hasLink() && !scene->node(spare)->hasLink());
        QVERIFY(!scene->linkedShapes().contains(here)); // other runs may have left linked shapes
        coord->requestUndo();
        settle(2);
        bSees(spare, QString(), here);
        QVERIFY(scene->linkedShapes().contains(here) && scene->linkedShapes().contains(spare));

        // ---- Deleting the target breaks the link; undoing the delete heals it.
        QCOMPARE(b.submit(new DeleteObjectsCommand(&b.scene, {spare}, "Delete")), QString());
        QTRY_VERIFY_WITH_TIMEOUT(scene->node(spare) == nullptr, 5000);
        QVERIFY(scene->linkTip(here).contains("deleted"));
        w.followLink(here);
        QCOMPARE(scene->currentPage(), home);
        QCOMPARE(b.undo(), QString());
        QTRY_VERIFY_WITH_TIMEOUT(scene->node(spare) != nullptr, 5000);
        w.followLink(here);
        QVERIFY(scene->node(spare)->isSelected());

        // Clean up: the routers on the home page, then the extra page (with Far-RTR).
        QCOMPARE(b.submit(new DeleteObjectsCommand(&b.scene, {here, spare}, "Delete")), QString());
        QCOMPARE(b.submit(new DeletePageCommand(&b.scene, &pb, page.id, "Delete Page")), QString());
    }

    // Assign to Layer with New Layer...: the layer is added to the page, then the
    // selection put on it; two undo steps, both seen by another user.
    void assignToNewLayer()
    {
        const QUrl server(qEnvironmentVariable("VISIO_E2E_URL"));
        const QString user = QStringLiteral("E2E_Y_") + uid().left(6);
        const auto login = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), true);
        QVERIFY2(login.ok, qPrintable(login.message));
        Client b(QStringLiteral("E2E_YB_") + uid().left(6));
        PageSet pb;
        b.scene.setPages(&pb);
        QObject::connect(&b.sync, &SyncClient::pagesReceived, &pb, &PageSet::setFromJson);
        b.sync.requestPages();
        QTRY_VERIFY_WITH_TIMEOUT(pb.loaded(), 5000);
        Page page;
        page.id = uid();
        page.name = QStringLiteral("Layers ") + page.id.left(4);
        page.sortOrder = pb.nextSortOrder();
        QCOMPARE(b.submit(new PageCommand(&b.scene, &pb, {{page.id, {}, page.toJson()}}, "New Page")), QString());
        const QString n1 = uid(), n2 = uid();
        ObjectRecord r1 = nodeRec(n1, 0, 0), r2 = nodeRec(n2, 300, 0);
        r1.properties.insert("page", page.id);
        r2.properties.insert("page", page.id);
        QCOMPARE(b.submit(new CreateObjectsCommand(&b.scene, {r1, r2}, "Add")), QString());

        MainWindow w;
        w.resize(1400, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.connectTo(server, user, login.token);
        VisioScene* scene = w.scene();
        QTRY_VERIFY_WITH_TIMEOUT(scene->node(n1) && scene->node(n2), 10000);
        auto* pages = w.findChild<PageSet*>();
        QTRY_VERIFY_WITH_TIMEOUT(pages->page(page.id) != nullptr, 5000);
        auto* coord = w.findChild<UndoCoordinator*>();
        auto* stack = w.findChild<QUndoStack*>();
        w.selectObjects({n1, n2}, false); // shows that page
        QCOMPARE(scene->currentPage(), page.id);

        QString layerId;
        QTimer::singleShot(300, &w, [&] {
            auto* dlg = qobject_cast<AssignLayerDialog*>(QApplication::activeModalWidget());
            if (!dlg)
                return;
            dlg->addNewLayer(QStringLiteral("Racks"));
            layerId = dlg->newLayers().first().id;
            dlg->accept();
        });
        w.assignLayers();
        QVERIFY(!layerId.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy() && stack->index() == 2, 10000);
        QCOMPARE(stack->text(0), QString("New Layer Racks"));
        QCOMPARE(stack->text(1), QString("Assign to Layer"));
        auto bLayers = [&](const QString& id) { return b.props(id).value("layers").toArray(); };
        QTRY_VERIFY_WITH_TIMEOUT(pb.page(page.id) && pb.page(page.id)->layers.size() == 1, 5000);
        QCOMPARE(pb.page(page.id)->layers.first().name, QString("Racks"));
        QTRY_COMPARE_WITH_TIMEOUT(bLayers(n1), QJsonArray{layerId}, 5000);
        QCOMPARE(bLayers(n2), QJsonArray{layerId});

        coord->requestUndo(); // off the layer
        QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy() && stack->index() == 1, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(bLayers(n1), QJsonArray(), 5000);
        QCOMPARE(pb.page(page.id)->layers.size(), 1);
        coord->requestUndo(); // the layer itself
        QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy() && stack->index() == 0, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(pb.page(page.id)->layers.isEmpty(), 5000);
        coord->requestRedo();
        coord->requestRedo();
        QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy() && stack->index() == 2, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(bLayers(n2), QJsonArray{layerId}, 5000);

        QCOMPARE(b.submit(new DeletePageCommand(&b.scene, &pb, page.id, "Delete Page")), QString());
    }

    // Layer visibility in a freshly connected window on the FIRST page (as after a
    // normal start): unticking Visible in View > Layers hides the layer's shapes,
    // container contents and connectors; ticking it shows them again; Undo too.
    void layerVisibilityInTheWindow()
    {
        const QUrl server(qEnvironmentVariable("VISIO_E2E_URL"));
        const QString user = QStringLiteral("E2E_V_") + uid().left(6);
        const auto login = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), true);
        QVERIFY2(login.ok, qPrintable(login.message));
        Client b(QStringLiteral("E2E_VB_") + uid().left(6));
        PageSet pb;
        b.scene.setPages(&pb);
        QObject::connect(&b.sync, &SyncClient::pagesReceived, &pb, &PageSet::setFromJson);
        b.sync.requestPages();
        QTRY_VERIFY_WITH_TIMEOUT(pb.loaded(), 5000);
        const Page* firstPage = pb.page(pb.firstPageId());
        QVERIFY(firstPage);
        const Page firstCopy = *firstPage; // pb's pages are replaced on every change
        const Page* first = &firstCopy;
        // A new layer on the first page, plus a shape, a container member and a connector on it.
        Page withLayer = *first;
        Layer layer;
        layer.id = uid().left(8);
        layer.name = QStringLiteral("Vis ") + layer.id;
        withLayer.layers.append(layer);
        QCOMPARE(b.submit(new PageCommand(&b.scene, &pb, {{first->id, first->toJson(), withLayer.toJson()}}, "Layers")),
                 QString());
        const QString box = uid(), inBox = uid(), n2 = uid(), e = uid();
        const int X = 80000 + QRandomGenerator::global()->bounded(1000) * 20;
        ObjectRecord rb;
        rb.id = box;
        rb.objectType = kTypeContainer;
        rb.properties = QJsonObject{{"x", X}, {"y", 0}, {"width", 400}, {"height", 300}, {"label", "Box"}, {"shape", "container"}};
        ObjectRecord r1 = nodeRec(inBox, 40, 60);
        r1.parentId = box;
        ObjectRecord r2 = nodeRec(n2, X + 600, 0);
        ObjectRecord re = edgeRec(e, inBox, n2);
        for (ObjectRecord* r : {&r1, &r2, &re})
            r->properties.insert("layers", QJsonArray{layer.id});
        QCOMPARE(b.submit(new CreateObjectsCommand(&b.scene, {rb, r1, r2, re}, "Add")), QString());

        MainWindow w;
        w.resize(1400, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.connectTo(server, user, login.token);
        VisioScene* scene = w.scene();
        QTRY_VERIFY_WITH_TIMEOUT(scene->node(inBox) && scene->node(n2) && scene->edge(e), 10000);
        auto* pages = w.findChild<PageSet*>();
        QTRY_VERIFY_WITH_TIMEOUT(pages->page(first->id) && pages->page(first->id)->layer(layer.id), 5000);
        QTest::qWait(300);
        QVERIFY(scene->node(inBox)->isVisible() && scene->node(n2)->isVisible() && scene->edge(e)->isVisible());
        auto* coord = w.findChild<UndoCoordinator*>();
        auto* stack = w.findChild<QUndoStack*>();

        // Untick Visible of that layer in View > Layers, OK.
        // Ticking / unticking shows at once (before OK); OK commits; Cancel restores.
        auto setVisible = [&](bool on, bool ok = true) {
            bool done = false, previewed = false, keptAfterOk = false;
            QTimer::singleShot(300, &w, [&] {
                auto* dlg = qobject_cast<LayersDialog*>(QApplication::activeModalWidget());
                if (dlg) {
                    for (int r = 0; r < dlg->tree()->topLevelItemCount(); ++r)
                        if (dlg->layerItem(r)->text(0) == layer.name)
                            dlg->layerItem(r)->setCheckState(LayersDialog::kVisible, on ? Qt::Checked : Qt::Unchecked);
                    previewed = scene->node(n2)->isVisible() == on && scene->edge(e)->isVisible() == on;
                    if (ok)
                        dlg->accept();
                    else
                        dlg->reject();
                    done = true;
                }
            });
            const int before = stack->index();
            w.showLayersDialog();
            keptAfterOk = scene->node(n2)->isVisible() == on; // no flicker back while the server answers
            QVERIFY(done);
            QVERIFY2(previewed, "the drawing did not follow the check box while the dialog was open");
            if (!ok) {
                QCOMPARE(stack->index(), before); // Cancel: nothing to undo
                return;
            }
            QVERIFY(keptAfterOk);
            QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy() && stack->index() == before + 1, 10000);
            QTest::qWait(200);
        };
        // Cancel: the preview hides them, Cancel shows them again, nothing is stored.
        setVisible(false, false);
        QVERIFY(scene->node(n2)->isVisible() && scene->edge(e)->isVisible());
        QVERIFY(pages->page(first->id)->layer(layer.id)->visible);
        setVisible(false);
        QTRY_VERIFY_WITH_TIMEOUT(!scene->node(n2)->isVisible(), 5000);
        QVERIFY(!scene->node(inBox)->isVisible());
        QVERIFY(!scene->edge(e)->isVisible());
        QVERIFY(scene->node(box)->isVisible()); // not on the layer
        // The other user sees the layer hidden too.
        QTRY_VERIFY_WITH_TIMEOUT(pb.page(first->id)->layer(layer.id) && !pb.page(first->id)->layer(layer.id)->visible, 5000);

        setVisible(true);
        QTRY_VERIFY_WITH_TIMEOUT(scene->node(n2)->isVisible(), 5000);
        QVERIFY(scene->node(inBox)->isVisible() && scene->edge(e)->isVisible());

        coord->requestUndo(); // back to hidden
        QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!scene->node(n2)->isVisible(), 5000);
        coord->requestUndo(); // visible again
        QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(scene->node(n2)->isVisible(), 5000);

        // Tidy up: the objects and the layer.
        QCOMPARE(b.submit(new DeleteObjectsCommand(&b.scene, {box, n2}, "Delete")), QString());
        const Page* now = pb.page(first->id);
        Page without = *now;
        without.layers.erase(std::remove_if(without.layers.begin(), without.layers.end(),
                                            [&](const Layer& l) { return l.id == layer.id; }),
                             without.layers.end());
        QCOMPARE(b.submit(new PageCommand(&b.scene, &pb, {{now->id, now->toJson(), without.toJson()}}, "Layers")),
                 QString());
    }

    // every shape moved without overlaps, and undo puts them all back.
    void reLayoutLargeNetwork()
    {
        const QUrl server(qEnvironmentVariable("VISIO_E2E_URL"));
        const QString user = QStringLiteral("E2E_L_") + uid().left(6);
        const auto login = AuthClient::loginBlocking(server, user, QStringLiteral("e2e-password-123"), true);
        QVERIFY2(login.ok, qPrintable(login.message));
        Client b(QStringLiteral("E2E_LB_") + uid().left(6));
        // A new page of its own, so other tests' shapes are not laid out too.
        PageSet pb;
        b.scene.setPages(&pb);
        QObject::connect(&b.sync, &SyncClient::pagesReceived, &pb, &PageSet::setFromJson);
        b.sync.requestPages();
        QTRY_VERIFY_WITH_TIMEOUT(pb.loaded(), 5000);
        Page page;
        page.id = uid();
        page.name = QStringLiteral("Layout ") + page.id.left(4);
        page.sortOrder = pb.nextSortOrder();
        QCOMPARE(b.submit(new PageCommand(&b.scene, &pb, {{page.id, {}, page.toJson()}}, "New Page")), QString());
        b.scene.setCurrentPage(page.id);
        // 300 shapes in one long row (a bad layout), linked as a tree.
        QVector<ObjectRecord> recs;
        QStringList ids;
        for (int i = 0; i < 300; ++i) {
            ids.append(uid());
            recs.append(nodeRec(ids.last(), i * 40, 0)); // overlapping (120 wide every 40)
        }
        for (int i = 1; i < 300; ++i)
            recs.append(edgeRec(uid(), ids[(i - 1) / 4], ids[i]));
        QCOMPARE(b.submit(new CreateObjectsCommand(&b.scene, recs, "Add")), QString());

        MainWindow w;
        w.resize(1400, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.connectTo(server, user, login.token);
        VisioScene* scene = w.scene();
        QTRY_VERIFY_WITH_TIMEOUT(scene->node(ids.last()) != nullptr, 10000);
        auto* pages = w.findChild<PageSet*>();
        QTRY_VERIFY_WITH_TIMEOUT(pages->page(page.id) != nullptr, 5000);
        w.selectObjects({ids.first()}, false); // shows that page
        scene->clearSelection();
        auto* coord = w.findChild<UndoCoordinator*>();
        auto* stack = w.findChild<QUndoStack*>();
        QElapsedTimer t;
        t.start();
        w.reLayout(int(core::LayoutStyle::HierarchyTopDown));
        QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy() && stack->count() == 1, 20000);
        qInfo("Re-Layout of 300 shapes confirmed in %lld ms", t.elapsed());
        QCOMPARE(stack->text(0), QString("Re-Layout: Hierarchy"));

        auto overlapping = [&](VisioScene& s) {
            QVector<QRectF> rects;
            for (const QString& id : ids) {
                const QJsonObject p = s.currentProperties(id);
                rects.append(QRectF(p.value("x").toDouble(), p.value("y").toDouble(), 120, 70));
            }
            int count = 0;
            for (int i = 0; i < rects.size(); ++i)
                for (int j = i + 1; j < rects.size(); ++j)
                    count += rects[i].intersects(rects[j]);
            return count;
        };
        QTRY_COMPARE_WITH_TIMEOUT(overlapping(b.scene), 0, 10000); // B: the server has the layout
        QVERIFY(b.props(ids[1]).value("y").toDouble() > b.props(ids[0]).value("y").toDouble()); // a tree, top down

        t.restart();
        coord->requestUndo();
        QTRY_VERIFY_WITH_TIMEOUT(!coord->isBusy() && stack->index() == 0, 20000);
        qInfo("Undo of the Re-Layout confirmed in %lld ms", t.elapsed());
        QTRY_COMPARE_WITH_TIMEOUT(b.props(ids[299]).value("x").toInt(), 299 * 40, 10000);
        QVERIFY(overlapping(b.scene) > 0); // the old (bad) layout is back

        // Clean up: delete the page with its shapes.
        QCOMPARE(b.submit(new DeletePageCommand(&b.scene, &pb, page.id, "Delete Page")), QString());
    }
};

QTEST_MAIN(TstUndoE2E)
#include "tst_undo_e2e.moc"
