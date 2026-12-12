// Editing layouts on a real ADS dock manager (offscreen): save/restore
// across sessions, reset, per-layout state, and discarding saved state from
// another layout version (spec M0 item 5, §B4.2).

#include <functional>
#include <QMap>
#include "layouts/layoutmanager.h"

#include "DockManager.h"
#include "DockWidget.h"

#include <QApplication>
#include <QLabel>
#include <QMainWindow>
#include <QSettings>
#include <QtTest>


namespace {

// A main window with three docks, arranged the way MainWindow::setupDocks
// does it: one centre, one left, one right.
struct Window {
    // Never deleted, only hidden: ADS's CDockManager connects to
    // QGuiApplication::focusWindowChanged without a context object
    // (DockManager.cpp, Linux only), so a deleted one gets called anyway.
    // The app has one dock manager for its whole life and never hits this.
    QMainWindow* window = new QMainWindow;
    ~Window() { window->hide(); }
    ads::CDockManager* docks = nullptr;
    LayoutManager* layouts = nullptr;

    Window(const QStringList& layoutIds = {"graph"},
           const QMap<QString, std::function<void(ads::CDockManager*)>>& arrange = {})
    {
        docks = new ads::CDockManager(window);
        auto add = [&](const QString& name, ads::DockWidgetArea area) {
            auto* dock = docks->createDockWidget(name);
            dock->setWidget(new QLabel(name));
            docks->addDockWidget(area, dock);
        };
        add("Graph", ads::CenterDockWidgetArea);
        add("2D View", ads::LeftDockWidgetArea);
        add("Properties", ads::RightDockWidgetArea);
        layouts = new LayoutManager(docks, window);
        for (const auto& id : layoutIds) {
            std::function<void()> f;
            if (arrange.contains(id))
                f = [this, a = arrange.value(id)]() { a(docks); };
            layouts->addLayout(id, id, 0, f);
        }
        window->resize(1200, 800);
        window->show();
        QCoreApplication::processEvents();
        layouts->captureDefaultsAndRestore();
    }
    bool visible(const QString& dock) const
    {
        return !docks->findDockWidget(dock)->isClosed();
    }
    void close(const QString& dock) { docks->findDockWidget(dock)->toggleView(false); }
};

} // namespace

class TestLayoutManager : public QObject {
    Q_OBJECT

private slots:
    void init() { QSettings().clear(); }
    void defaultsWithNothingSaved();
    void restoresTheUsersLayoutNextSession();
    void resetGoesBackToTheDefault();
    void eachLayoutKeepsItsOwnArrangement();
    void ignoresStateFromAnotherVersion();
    void arrangedLayoutStartsArranged();
};

void TestLayoutManager::defaultsWithNothingSaved()
{
    Window w;
    QVERIFY(w.layouts->isReady());
    QCOMPARE(w.layouts->currentLayout(), QString("graph"));
    QVERIFY(w.visible("Graph") && w.visible("2D View") && w.visible("Properties"));
}

void TestLayoutManager::restoresTheUsersLayoutNextSession()
{
    {
        Window w;
        w.close("2D View");
        w.layouts->save();
    }
    Window next;
    QVERIFY(!next.visible("2D View"));
    QVERIFY(next.visible("Properties"));
}

void TestLayoutManager::resetGoesBackToTheDefault()
{
    {
        Window w;
        w.close("Properties");
        w.layouts->save();
    }
    Window w;
    QVERIFY(!w.visible("Properties"));
    w.layouts->resetCurrent();
    QVERIFY(w.visible("Properties"));
    // And it stays reset next session.
    w.layouts->save();
    Window next;
    QVERIFY(next.visible("Properties"));
}

void TestLayoutManager::eachLayoutKeepsItsOwnArrangement()
{
    Window w({"graph", "shader"});
    w.layouts->switchTo("shader");
    QCOMPARE(w.layouts->currentLayout(), QString("shader"));
    w.close("2D View");

    w.layouts->switchTo("graph");
    QVERIFY(w.visible("2D View"));
    w.layouts->switchTo("shader");
    QVERIFY(!w.visible("2D View"));

    // Both survive a restart, along with which one was current.
    w.layouts->save();
    Window next({"graph", "shader"});
    QCOMPARE(next.layouts->currentLayout(), QString("shader"));
    QVERIFY(!next.visible("2D View"));
    next.layouts->switchTo("graph");
    QVERIFY(next.visible("2D View"));
}

void TestLayoutManager::ignoresStateFromAnotherVersion()
{
    {
        Window w;
        w.close("2D View");
        w.layouts->save();
    }
    QSettings().setValue("layouts/version", LayoutManager::kStateVersion + 1);
    Window next;
    QVERIFY(next.visible("2D View"));
}

void TestLayoutManager::arrangedLayoutStartsArranged()
{
    // Presentation-style: its default comes from code, not from the docks
    // as built, and building it leaves the startup layout as it was.
    auto present = [](ads::CDockManager* docks) {
        docks->findDockWidget("Graph")->toggleView(false);
        docks->findDockWidget("2D View")->toggleView(false);
    };
    Window w({"graph", "presentation"}, {{"presentation", present}});
    QCOMPARE(w.layouts->currentLayout(), QString("graph"));
    QVERIFY(w.visible("Graph") && w.visible("2D View"));

    w.layouts->switchTo("presentation");
    QVERIFY(!w.visible("Graph"));
    QVERIFY(!w.visible("2D View"));
    QVERIFY(w.visible("Properties"));

    w.layouts->switchTo("graph");
    QVERIFY(w.visible("Graph") && w.visible("2D View"));
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    // Never touch the real app's settings.
    QCoreApplication::setOrganizationName("texturelab-tests");
    QCoreApplication::setApplicationName("tst_layoutmanager");
    TestLayoutManager test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_layoutmanager.moc"
