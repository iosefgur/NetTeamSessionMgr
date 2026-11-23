// Links offline. A link is a property of any ordinary shape (properties.link_target)
// and links are two-way pairs (A -> B comes with B -> A). The shape keeps its ports,
// validation and reports, and gets a chain badge; clicking the badge follows the link
// to its partner on this or another page; the page-aware view history (Previous / Next
// View returns across pages); broken links; which shapes a link change touches; the
// target picker; the clipboard keeping pairs. (Linking / changing / removing through
// the server + Undo: tst_undo_e2e::linksAcrossPages.)
#include "canvas/VisioNodeItem.h"
#include "canvas/VisioScene.h"
#include "model/Clipboard.h"
#include "model/GraphTypes.h"
#include "model/Pages.h"
#include "model/Validator.h"
#include "ui/CanvasView.h"
#include "ui/ConnectDialog.h"
#include "ui/MainWindow.h"

#include <QApplication>
#include <QComboBox>
#include <QJsonArray>
#include <QListWidget>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTabBar>
#include <QtTest>

using namespace visio;

namespace {

const QString kP2 = "22222222-0000-0000-0000-000000000000";
const QString kCore = "00000000-0000-0000-0000-0000000000a1";   // page 1 <-> kToCore
const QString kEdge = "00000000-0000-0000-0000-0000000000a5";   // page 2 <-> kToEdge
const QString kToEdge = "00000000-0000-0000-0000-0000000000c1"; // page 1 <-> kEdge (page 2)
const QString kToCore = "00000000-0000-0000-0000-0000000000c2"; // page 1 <-> kCore (same page)
const QString kBroken = "00000000-0000-0000-0000-0000000000c3"; // page 1 -> deleted shape
const QString kPlain = "00000000-0000-0000-0000-0000000000c4";  // page 1, no link
const QString kDead = "00000000-0000-0000-0000-00000000dead";

QJsonArray pagesJson()
{
    return QJsonArray{
        QJsonObject{{"id", kDefaultPageId}, {"name", "Core"}, {"sort_order", 0}, {"version", 1}, {"layers", QJsonArray()}},
        QJsonObject{{"id", kP2}, {"name", "Edge"}, {"sort_order", 1}, {"version", 1}, {"layers", QJsonArray()}},
    };
}

QJsonObject obj(const QString& id, QJsonObject props)
{
    return {{"id", id}, {"object_type", "NODE"}, {"parent_id", QJsonValue()},
            {"version", 1}, {"locked_by", QJsonValue()}, {"properties", props}};
}

QJsonObject device(int x, int y, const QString& label, const QString& page = QString(),
                   const QString& linkTarget = QString())
{
    QJsonObject p{{"x", x}, {"y", y}, {"width", 120}, {"height", 80}, {"label", label}, {"shape", "router"}};
    if (!page.isEmpty())
        p.insert("page", page);
    if (!linkTarget.isEmpty())
        p.insert("link_target", linkTarget);
    return p;
}

void load(VisioScene& scene)
{
    scene.loadSnapshot(QJsonArray{obj(kCore, device(0, 0, "Core-RTR", QString(), kToCore)),
                                  obj(kEdge, device(3000, 2000, "Edge-RTR", kP2, kToEdge)),
                                  obj(kToEdge, device(400, 0, "Uplink-RTR", QString(), kEdge)),
                                  obj(kToCore, device(400, 200, "Peer-RTR", QString(), kCore)),
                                  obj(kBroken, device(400, 400, "Old-RTR", QString(), kDead)),
                                  obj(kPlain, device(0, 400, "Plain-RTR"))},
                       QJsonArray());
}

struct Fixture {
    MainWindow w;
    CanvasView* view = nullptr;
    VisioScene* scene = nullptr;
    PageSet* pages = nullptr;

    Fixture()
    {
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        view = w.findChild<CanvasView*>();
        pages = w.findChild<PageSet*>();
        scene = w.scene();
        pages->setFromJson(pagesJson());
        load(*scene);
        scene->setCurrentPage(kDefaultPageId);
        view->setZoom(1.0);
        view->centerOn(200, 100);
        view->markView("start");
    }
    QString status() const { return w.statusBar()->currentMessage(); }
    QPoint badgeAt(const QString& id) const
    {
        QRectF r;
        if (!scene->linkBadgeRect(id, &r))
            return {-1, -1};
        return view->mapFromScene(r.center());
    }
};

} // namespace

class TstLinks : public QObject {
    Q_OBJECT

private slots:
    void anyShapeCanHaveALink()
    {
        Fixture f;
        VisioNodeItem* toEdge = f.scene->node(kToEdge);
        QVERIFY(toEdge->hasLink() && !f.scene->node(kPlain)->hasLink());
        QCOMPARE(toEdge->linkTarget(), kEdge);
        QCOMPARE(toEdge->shapeName(), QString("router")); // still the same kind of shape
        QCOMPARE(f.scene->linkedShapes().size(), 5);
        QCOMPARE(f.scene->linksTo(kCore), QStringList{kToCore});
        // An ordinary device: it keeps its ports and stays in validation.
        QVERIFY(toEdge->portAt(toEdge->portScenePos(core::PortSide::East), 20, nullptr));
        QCOMPARE(graphViewOf(f.scene).nodes.size(), 6);
        // Badge: inside the shape's bottom-right corner, only for shapes on this page.
        QRectF badge;
        QVERIFY(f.scene->linkBadgeRect(kToEdge, &badge));
        QVERIFY(toEdge->bodySceneRect().contains(badge));
        QVERIFY(badge.center().x() > toEdge->bodySceneRect().center().x());
        QVERIFY(badge.center().y() > toEdge->bodySceneRect().center().y());
        QVERIFY(!f.scene->linkBadgeRect(kPlain, &badge));
        QVERIFY(!f.scene->linkBadgeRect(kEdge, &badge)); // on page 2: hidden
        QCOMPARE(f.scene->linkBadgeAt(f.view->mapToScene(f.badgeAt(kToEdge))), kToEdge);
        QVERIFY(f.scene->linkBadgeAt(toEdge->bodySceneRect().center()).isEmpty());
        // Tooltips: where it goes, or that the partner is gone.
        QVERIFY(f.scene->linkTip(kToEdge).contains("Edge-RTR"));
        QVERIFY(f.scene->linkTip(kToEdge).contains("on Edge"));
        QVERIFY(f.scene->linkTip(kToCore).contains("on this page"));
        QVERIFY(f.scene->linkTip(kBroken).contains("deleted"));
        QVERIFY(f.scene->linkTip(kPlain).isEmpty());
        QVERIFY(!f.view->grab().isNull()); // paints (normal and broken badges)
        // The badge keeps its size on screen when zooming.
        QRectF at1;
        f.scene->linkBadgeRect(kToEdge, &at1);
        f.view->setZoom(2.0);
        QRectF at2;
        f.scene->linkBadgeRect(kToEdge, &at2);
        QVERIFY(std::abs(at2.width() * 2.0 - at1.width()) < 1e-6);
    }

    // Loading a snapshot is one batch: objectsChanged (the link index rebuild, validation,
    // Find...) once, not once per object - that was O(n^2), 15-45 s on a 14 000-object
    // diagram. The index is still complete afterwards.
    void snapshotLoadIsOneBatch()
    {
        VisioScene scene(nullptr);
        QSignalSpy changed(&scene, &VisioScene::objectsChanged);
        QSignalSpy reset(&scene, &VisioScene::graphReset);
        load(scene);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(reset.count(), 1);
        QCOMPARE(scene.linkedShapes().size(), 5);
    }

    void linksArePairs()
    {
        Fixture f;
        using Want = QHash<QString, QString>;
        // Linking a plain shape to one already paired: both sides set, the old pair's
        // far side released.
        QCOMPARE(f.w.linkPairChanges(kPlain, kEdge), (Want{{kPlain, kEdge}, {kEdge, kPlain}, {kToEdge, QString()}}));
        // Re-pairing two paired shapes: four shapes change.
        QCOMPARE(f.w.linkPairChanges(kToEdge, kCore),
                 (Want{{kToEdge, kCore}, {kCore, kToEdge}, {kEdge, QString()}, {kToCore, QString()}}));
        // Removing from either side clears both.
        QCOMPARE(f.w.linkPairChanges(kToEdge, QString()), (Want{{kToEdge, QString()}, {kEdge, QString()}}));
        QCOMPARE(f.w.linkPairChanges(kEdge, QString()), (Want{{kToEdge, QString()}, {kEdge, QString()}}));
        // Already so: nothing to do.
        QVERIFY(f.w.linkPairChanges(kToEdge, kEdge).isEmpty());
        QVERIFY(f.w.linkPairChanges(kPlain, QString()).isEmpty());
        // A broken (one-sided) link: re-linking sets both sides; the deleted id is ignored.
        QCOMPARE(f.w.linkPairChanges(kBroken, kPlain), (Want{{kBroken, kPlain}, {kPlain, kBroken}}));
        // A one-sided link is repaired by linking it again.
        f.scene->applyPropertiesLocal(kEdge, QJsonObject{{"link_target", QString()}}, 1);
        QCOMPARE(f.w.linkPairChanges(kToEdge, kEdge), (Want{{kEdge, kToEdge}}));
    }

    void followAcrossPagesAndBack()
    {
        Fixture f;
        const QPointF startCenter = f.view->viewCenter();
        const qreal startZoom = f.view->zoom();
        f.w.followLink(kToEdge);
        QCOMPARE(f.scene->currentPage(), kP2);
        QCOMPARE(f.w.findChild<QTabBar*>("pageTabs")->currentIndex(), 1);
        VisioNodeItem* edge = f.scene->node(kEdge);
        QVERIFY(edge->isSelected() && edge->isVisible());
        QVERIFY(QLineF(f.view->viewCenter(), edge->bodySceneRect().center()).length() < 3.0);
        QCOMPARE(f.view->page(), kP2);
        const auto& h = f.view->viewHistory();
        QCOMPARE(h[f.view->viewHistoryIndex()].label, QString("Link to Edge-RTR"));
        QCOMPARE(h[f.view->viewHistoryIndex()].page, kP2);
        QVERIFY(f.status().contains("Previous View"));

        // Previous View: back on page 1, exactly where we were.
        QVERIFY(f.view->canGoBack());
        f.view->goBack();
        QCOMPARE(f.scene->currentPage(), kDefaultPageId);
        QCOMPARE(f.view->page(), kDefaultPageId);
        QVERIFY(QLineF(f.view->viewCenter(), startCenter).length() < 3.0);
        QCOMPARE(f.view->zoom(), startZoom);
        QVERIFY(f.scene->node(kToEdge)->isVisible());

        // Next View: to the partner again.
        QVERIFY(f.view->canGoForward());
        f.view->goForward();
        QCOMPARE(f.scene->currentPage(), kP2);
        QVERIFY(QLineF(f.view->viewCenter(), edge->bodySceneRect().center()).length() < 3.0);

        // The partner's own badge leads back (page 2 -> page 1).
        f.w.followLink(kEdge);
        QCOMPARE(f.scene->currentPage(), kDefaultPageId);
        QVERIFY(f.scene->node(kToEdge)->isSelected());
        f.view->goBack();
        QCOMPARE(f.scene->currentPage(), kP2);
    }

    void pageTabsAreInTheViewHistory()
    {
        Fixture f;
        auto* tabs = f.w.findChild<QTabBar*>("pageTabs");
        const QPointF startCenter = f.view->viewCenter();
        tabs->setCurrentIndex(1);
        QCOMPARE(f.scene->currentPage(), kP2);
        f.view->goBack(); // Previous View after a page switch shows the previous page again
        QCOMPARE(f.scene->currentPage(), kDefaultPageId);
        QCOMPARE(tabs->currentIndex(), 0);
        QVERIFY(QLineF(f.view->viewCenter(), startCenter).length() < 3.0);
    }

    void followOnThisPageAndBrokenLinks()
    {
        Fixture f;
        f.view->centerOn(2000, 2000); // the partner is out of view
        f.view->markView("away");
        f.w.followLink(kToCore);
        QCOMPARE(f.scene->currentPage(), kDefaultPageId);
        QVERIFY(f.scene->node(kCore)->isSelected());
        QVERIFY(QLineF(f.view->viewCenter(), f.scene->node(kCore)->bodySceneRect().center()).length() < 3.0);
        f.view->goBack();
        QVERIFY(QLineF(f.view->viewCenter(), QPointF(2000, 2000)).length() < 3.0);

        const int entries = int(f.view->viewHistory().size());
        f.w.followLink(kBroken);
        QCOMPARE(f.scene->currentPage(), kDefaultPageId);
        QVERIFY(f.status().contains("deleted"));
        QCOMPARE(int(f.view->viewHistory().size()), entries); // nothing recorded
        // A shape without a link: nothing happens.
        f.w.followLink(kPlain);
        QCOMPARE(int(f.view->viewHistory().size()), entries);
    }

    void badgeClickFollowsBodyClickSelects()
    {
        Fixture f;
        VisioNodeItem* toCore = f.scene->node(kToCore);
        f.view->centerOn(toCore->bodySceneRect().center());
        f.view->markView("near");
        const QPointF before = toCore->pos();
        // A click on the shape itself: selects it, as for any shape; no jump.
        QTest::mouseClick(f.view->viewport(), Qt::LeftButton, {}, f.view->mapFromScene(toCore->bodySceneRect().center()));
        QTest::qWait(50);
        QVERIFY(toCore->isSelected());
        QVERIFY(!f.scene->node(kCore)->isSelected());
        // A click on its badge: follows (queued); the shape is not moved.
        f.scene->clearSelection();
        QTest::mouseClick(f.view->viewport(), Qt::LeftButton, {}, f.badgeAt(kToCore));
        QTRY_VERIFY_WITH_TIMEOUT(f.scene->node(kCore)->isSelected(), 2000);
        QVERIFY(!toCore->isSelected());
        QCOMPARE(toCore->pos(), before);
        // Shift+click on the badge: selection only, no jump.
        f.view->centerOn(toCore->bodySceneRect().center());
        f.scene->clearSelection();
        QTest::mouseClick(f.view->viewport(), Qt::LeftButton, Qt::ShiftModifier, f.badgeAt(kToCore));
        QTest::qWait(50);
        QVERIFY(!f.scene->node(kCore)->isSelected());
    }

    void targetPicker()
    {
        Fixture f;
        // Changing a link: the Page box opens on the present partner's page, the partner
        // is preselected and the page name is shown.
        ConnectDialog dlg(f.scene, kToEdge, nullptr, ConnectDialog::Purpose::LinkTarget, kEdge);
        auto* list = dlg.findChild<QListWidget*>();
        auto* page = dlg.findChild<QComboBox*>();
        QVERIFY(list && page);
        QCOMPARE(page->count(), 3); // All pages, Core, Edge
        QCOMPARE(dlg.pageFilter(), kP2);
        QCOMPARE(page->currentText(), QString("Edge"));
        QCOMPARE(list->count(), 1);
        QVERIFY(dlg.windowTitle().contains("Uplink-RTR"));
        QVERIFY(list->currentItem()->text().startsWith("Edge-RTR"));
        QVERIFY(list->currentItem()->text().endsWith("Edge"));
        // All pages: every shape on every page except the shape itself (linked shapes too).
        dlg.setPageFilter(QString());
        QCOMPARE(list->count(), 5);
        QVERIFY(list->currentItem()->text().startsWith("Edge-RTR")); // still preselected
        // One page: only that page's shapes (the source itself excluded).
        dlg.setPageFilter(kDefaultPageId);
        QCOMPARE(list->count(), 4);
        for (int i = 0; i < list->count(); ++i)
            QVERIFY(list->item(i)->text().endsWith("Core"));
        dlg.setPageFilter(kP2);
        QCOMPARE(list->count(), 1);
        dlg.accept();
        QCOMPARE(dlg.targetId(), kEdge);
        // A new link (no present target) starts on All pages.
        ConnectDialog fresh(f.scene, kPlain, nullptr, ConnectDialog::Purpose::LinkTarget);
        QCOMPARE(fresh.pageFilter(), QString());
        QCOMPARE(fresh.findChild<QListWidget*>()->count(), 5);
        // Connect to...: this page only; linked shapes are ordinary targets; no Page box.
        ConnectDialog connect(f.scene, kCore, nullptr);
        QCOMPARE(connect.findChild<QListWidget*>()->count(), 4);
        QVERIFY(!connect.findChild<QComboBox*>());
    }

    void clipboardKeepsPairs()
    {
        Fixture f;
        // A pair copied together: the two copies are linked to each other.
        const QVector<ObjectRecord> recs = clip::instantiate(clip::capture(f.scene, {kCore, kToCore}), QPointF(40, 40));
        QCOMPARE(recs.size(), 2);
        QVERIFY(recs[0].id != kCore && recs[0].id != kToCore);
        QCOMPARE(recs[0].properties.value(kLinkTargetKey).toString(), recs[1].id);
        QCOMPARE(recs[1].properties.value(kLinkTargetKey).toString(), recs[0].id);
        // One side alone: the copy has no link (its partner can't link back to two shapes).
        const QVector<ObjectRecord> alone = clip::instantiate(clip::capture(f.scene, {kToEdge}), QPointF(40, 40));
        QCOMPARE(alone.size(), 1);
        QCOMPARE(alone.first().properties.value(kLinkTargetKey).toString(), QString());
    }
};

QTEST_MAIN(TstLinks)
#include "tst_links.moc"
