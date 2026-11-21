// Help > User Manual: the manual compiled in as :/manual, its contents tree, section links,
// search (highlights, next / previous, tree filter) and the F1 / Help tab wiring.
#include "ui/HelpWindow.h"
#include "ui/MainWindow.h"

#include <QAction>
#include <QFile>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTreeWidget>
#include <QtTest>

using namespace visio;

class TstHelp : public QObject {
    Q_OBJECT

private slots:
    void manualIsCompiledIn()
    {
        QVERIFY(QFile::exists(":/manual/USER_MANUAL.md"));
        // Every image the manual references is in the resources too.
        QFile f(":/manual/USER_MANUAL.md");
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QString md = QString::fromUtf8(f.readAll());
        const QRegularExpression img(R"(!\[[^\]]*\]\(([^)]+)\))");
        int images = 0;
        for (auto it = img.globalMatch(md); it.hasNext(); ++images) {
            const QString path = it.next().captured(1);
            QVERIFY2(QFile::exists(":/manual/" + path), qPrintable(path));
        }
        QVERIFY(images >= 20);
    }

    void slugsMatchGitHub()
    {
        QCOMPARE(HelpWindow::slugify("13. Databases: sessions, backups and restores"),
                 QString("13-databases-sessions-backups-and-restores"));
        QCOMPARE(HelpWindow::slugify("2.1 What you need"), QString("21-what-you-need"));
        QCOMPARE(HelpWindow::slugify("Scenario A: First day in a new team"),
                 QString("scenario-a-first-day-in-a-new-team"));
    }

    void contentsAndLinks()
    {
        HelpWindow w;
        QVERIFY(w.isLoaded());
        QTreeWidget* tree = w.contentsTree();
        QCOMPARE(tree->topLevelItemCount(), 15); // sections 1..15 ("Contents" is not listed)
        QVERIFY(tree->topLevelItem(0)->text(0).startsWith("1."));
        QVERIFY(tree->topLevelItem(12)->childCount() >= 5); // 13.x database subsections

        // Every internal link in the manual leads to a heading.
        QFile f(":/manual/USER_MANUAL.md");
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QString md = QString::fromUtf8(f.readAll());
        const QStringList anchors = w.anchors();
        const QRegularExpression link(R"(\]\(#([^)]+)\))");
        for (auto it = link.globalMatch(md); it.hasNext();) {
            const QString a = it.next().captured(1);
            QVERIFY2(anchors.contains(a), qPrintable(a));
        }

        // Clicking a link jumps to that section.
        emit w.browser()->anchorClicked(QUrl("#8-validating-the-network"));
        QCOMPARE(w.currentSection(), QString("8-validating-the-network"));
        QVERIFY(w.showTopic("15-troubleshooting"));
        QCOMPARE(w.currentSection(), QString("15-troubleshooting"));
        QVERIFY(w.showTopic("13."));
        QCOMPARE(w.currentSection(), QString("13-databases-sessions-backups-and-restores"));
        QVERIFY(!w.showTopic("no-such-section"));

        // Large screenshots are scaled to fit.
        bool sawImage = false;
        for (QTextBlock b = w.browser()->document()->begin(); b.isValid(); b = b.next())
            for (auto it = b.begin(); !it.atEnd(); ++it)
                if (it.fragment().charFormat().isImageFormat()) {
                    sawImage = true;
                    const QTextImageFormat fmt = it.fragment().charFormat().toImageFormat();
                    QVERIFY(fmt.width() <= 0 || fmt.width() <= 760);
                }
        QVERIFY(sawImage);
    }

    void search()
    {
        HelpWindow w;
        w.search("pg_restore");
        QVERIFY(w.matchCount() >= 1);
        QCOMPARE(w.currentMatch(), 0);
        QVERIFY(w.browser()->textCursor().selectedText().compare("pg_restore", Qt::CaseInsensitive) == 0);
        QVERIFY(w.statusText().contains("of"));

        w.search("backup");
        const int n = w.matchCount();
        QVERIFY(n > 3);
        // The tree shows only sections with matches, with their counts.
        QTreeWidget* tree = w.contentsTree();
        int visible = 0;
        bool dbVisible = false;
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem* it = tree->topLevelItem(i);
            if (it->isHidden())
                continue;
            ++visible;
            QVERIFY(it->text(0).contains('('));
            if (it->text(0).startsWith("13."))
                dbVisible = true;
        }
        QVERIFY(dbVisible);
        QVERIFY(visible < 15);

        // Next / previous wrap around.
        const int first = w.currentMatch();
        w.findNext();
        QCOMPARE(w.currentMatch(), (first + 1) % n);
        w.findPrevious();
        w.findPrevious();
        QCOMPARE(w.currentMatch(), (first - 1 + n) % n);

        // Clicking a section while searching goes to its first match.
        QTreeWidgetItem* db = nullptr;
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            if (tree->topLevelItem(i)->text(0).startsWith("13."))
                db = tree->topLevelItem(i);
        QVERIFY(db);
        emit tree->itemClicked(db, 0);
        QVERIFY(w.currentSection().startsWith("13"));
        QVERIFY(w.browser()->textCursor().hasSelection());

        // No match: nothing highlighted, the tree is empty.
        w.search("zzqx-not-in-the-manual");
        QCOMPARE(w.matchCount(), 0);
        QCOMPARE(w.statusText(), QString("No matches"));
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            QVERIFY(tree->topLevelItem(i)->isHidden());

        // Clearing restores the full contents.
        w.search(QString());
        QCOMPARE(w.matchCount(), 0);
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            QVERIFY(!tree->topLevelItem(i)->isHidden());
    }

    void f1OpensHelp()
    {
        MainWindow mw;
        QAction* help = nullptr;
        for (QAction* a : mw.actions())
            if (a->shortcut() == QKeySequence(QKeySequence::HelpContents))
                help = a;
        QVERIFY(help);
        QVERIFY(!mw.findChild<HelpWindow*>());
        help->trigger();
        auto* hw = mw.findChild<HelpWindow*>();
        QVERIFY(hw);
        QVERIFY(hw->isVisible());
        QVERIFY(hw->isWindow());
        // A second F1 reuses the same window; a topic jumps there.
        mw.showHelp("14-keyboard-and-mouse-reference");
        QCOMPARE(mw.findChildren<HelpWindow*>().size(), 1);
        QCOMPARE(hw->currentSection(), QString("14-keyboard-and-mouse-reference"));
        hw->close();
    }
};

QTEST_MAIN(TstHelp)
#include "tst_help.moc"
