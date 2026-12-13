#pragma once

// Editing layouts ("workspaces"): named arrangements of the dock panels the
// user switches between, Blender-style (spec §B4.2, built in M0).
//
// Built on ADS perspectives. Each layout has a default arrangement, captured
// from the docks as the app builds them, and the user's own version of it,
// saved when they leave the layout or quit and restored next session. Reset
// Layout goes back to the default. Graph is today's arrangement; Shader
// (M4) and Presentation (M3) arrange the same docks their way.

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <functional>

class QAction;
class QActionGroup;
class QMenu;
class QWidget;
namespace ads {
class CDockManager;
}

class LayoutManager : public QObject {
    Q_OBJECT

public:
    explicit LayoutManager(ads::CDockManager* dockManager,
                           QObject* parent = nullptr);

    // Registers a layout. Its shortcut is Ctrl+<shortcutNumber>, or the next
    // number in registration order when 0. The first one registered is the
    // startup default, arranged as the docks were built; the others give an
    // `arrange` that moves the docks into theirs (captureDefaultsAndRestore
    // records the result as the layout's default).
    void addLayout(const QString& id, const QString& title, int shortcutNumber = 0,
                   std::function<void()> arrange = {});

    // Once the window is shown and laid out: records the current dock state
    // as the default of the current layout, then applies the user's saved
    // version of it, if any. Before this, switching and saving do nothing.
    void captureDefaultsAndRestore();
    bool isReady() const { return ready; }

    void switchTo(const QString& id);
    // Puts the current layout back to its default arrangement.
    void resetCurrent();
    // Writes every layout's current arrangement to QSettings.
    void save();

    QString currentLayout() const { return current; }
    QStringList layoutIds() const;

    // Fills a "Window" menu: the layouts (checkable, Ctrl+1..), Reset
    // Layout, and a toggle per dock panel so a closed one can come back.
    void populateMenu(QMenu* menu);
    // Segmented buttons for the toolbar, one per layout.
    QWidget* createSwitcher(QWidget* parent);

    // Bumped when the dock set changes in a way an old saved state can't be
    // restored into (a dock renamed or split, or a new one a saved state
    // would leave hidden). Saved state from another version is discarded
    // rather than half-applied.
    // 2: the Project panel (M2).
    // 3: the Scene panel and the Presentation layout (M3).
    // 4: the Shader Editor panel and the Shader layout (M4).
    static constexpr int kStateVersion = 5;

signals:
    void layoutChanged(const QString& id);

private:
    struct Layout {
        QString id;
        QString title;
        QByteArray defaultState;
        QAction* action = nullptr;
        std::function<void()> arrange;
    };
    Layout* find(const QString& id);

    ads::CDockManager* dockManager;
    QList<Layout> layouts;
    QActionGroup* actionGroup;
    QAction* resetAction;
    QString current;
    bool ready = false;
};
