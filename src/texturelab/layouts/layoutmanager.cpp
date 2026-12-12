#include "layoutmanager.h"

#include "DockManager.h"
#include "DockWidget.h"

#include <QAction>
#include <QActionGroup>
#include <QHBoxLayout>
#include <QMenu>
#include <QSettings>
#include <QToolButton>

namespace {
const char* kSettingsGroup = "layouts";
} // namespace

LayoutManager::LayoutManager(ads::CDockManager* dockManager, QObject* parent)
    : QObject(parent), dockManager(dockManager)
{
    actionGroup = new QActionGroup(this);
    actionGroup->setExclusive(true);
    resetAction = new QAction("Reset Layout", this);
    connect(resetAction, &QAction::triggered, this, &LayoutManager::resetCurrent);
}

void LayoutManager::addLayout(const QString& id, const QString& title, int shortcutNumber,
                              std::function<void()> arrange)
{
    Layout layout;
    layout.id = id;
    layout.title = title;
    layout.arrange = std::move(arrange);
    layout.action = new QAction(title + " Layout", this);
    layout.action->setCheckable(true);
    layout.action->setData(id);
    layout.action->setShortcut(QKeySequence(
        QString("Ctrl+%1").arg(shortcutNumber > 0 ? shortcutNumber : layouts.size() + 1)));
    // Window-wide, so it works whichever panel has focus.
    layout.action->setShortcutContext(Qt::ApplicationShortcut);
    actionGroup->addAction(layout.action);
    connect(layout.action, &QAction::triggered, this,
            [this, id]() { switchTo(id); });
    layouts.append(layout);

    if (current.isEmpty()) {
        current = id;
        layout.action->setChecked(true);
    }
}

LayoutManager::Layout* LayoutManager::find(const QString& id)
{
    for (auto& layout : layouts)
        if (layout.id == id)
            return &layout;
    return nullptr;
}

QStringList LayoutManager::layoutIds() const
{
    QStringList ids;
    for (const auto& layout : layouts)
        ids << layout.id;
    return ids;
}

void LayoutManager::captureDefaultsAndRestore()
{
    if (ready || layouts.isEmpty())
        return;
    ready = true;

    // The docks as setupDocks() arranged them are the current layout's
    // default. (Later layouts arrange their docks in code and capture theirs
    // the same way when registered with an arrangement.)
    QByteArray startState;
    if (auto* layout = find(current)) {
        layout->defaultState = dockManager->saveState(kStateVersion);
        startState = layout->defaultState;
    }
    // The other layouts arrange the same docks their way; record that, then
    // put the startup arrangement back.
    for (auto& layout : layouts) {
        if (layout.id == current || !layout.arrange)
            continue;
        layout.arrange();
        layout.defaultState = dockManager->saveState(kStateVersion);
        dockManager->restoreState(startState, kStateVersion);
    }

    QSettings settings;
    settings.beginGroup(kSettingsGroup);
    if (settings.value("version").toInt() == kStateVersion) {
        dockManager->loadPerspectives(settings);
        const QString saved = settings.value("current").toString();
        if (find(saved))
            current = saved;
        if (dockManager->perspectiveNames().contains(current))
            dockManager->openPerspective(current);
    }
    settings.endGroup();

    if (auto* layout = find(current))
        layout->action->setChecked(true);
    emit layoutChanged(current);
}

void LayoutManager::switchTo(const QString& id)
{
    auto* target = find(id);
    if (!ready || !target)
        return;
    if (id == current) {
        target->action->setChecked(true);
        return;
    }
    // Keep the user's changes to the layout they're leaving.
    dockManager->addPerspective(current);
    current = id;
    if (dockManager->perspectiveNames().contains(id))
        dockManager->openPerspective(id);
    else if (!target->defaultState.isEmpty())
        dockManager->restoreState(target->defaultState, kStateVersion);
    target->action->setChecked(true);
    emit layoutChanged(id);
}

void LayoutManager::resetCurrent()
{
    auto* layout = find(current);
    if (!ready || !layout || layout->defaultState.isEmpty())
        return;
    dockManager->restoreState(layout->defaultState, kStateVersion);
    // Forget the user's version too, or switching away and back would bring
    // it back.
    dockManager->removePerspective(current);
}

void LayoutManager::save()
{
    if (!ready)
        return;
    dockManager->addPerspective(current);
    QSettings settings;
    settings.beginGroup(kSettingsGroup);
    settings.setValue("version", kStateVersion);
    settings.setValue("current", current);
    dockManager->savePerspectives(settings);
    settings.endGroup();
}

void LayoutManager::populateMenu(QMenu* menu)
{
    for (const auto& layout : layouts)
        menu->addAction(layout.action);
    menu->addAction(resetAction);
    menu->addSeparator();

    // One toggle per panel, so a closed panel can be brought back. ADS keeps
    // each dock's toggleViewAction in sync with its visibility.
    auto* panels = menu->addMenu("Panels");
    connect(panels, &QMenu::aboutToShow, this, [this, panels]() {
        panels->clear();
        const auto docks = dockManager->dockWidgetsMap();
        for (auto* dock : docks)
            panels->addAction(dock->toggleViewAction());
    });
}

QWidget* LayoutManager::createSwitcher(QWidget* parent)
{
    auto* box = new QWidget(parent);
    box->setObjectName("LayoutSwitcher");
    auto* row = new QHBoxLayout(box);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    for (const auto& layout : layouts) {
        auto* button = new QToolButton(box);
        button->setObjectName("LayoutSwitcherButton");
        button->setCheckable(true);
        button->setText(layout.title);
        button->setToolTip(QString("%1 layout (%2)")
                               .arg(layout.title,
                                    layout.action->shortcut().toString(
                                        QKeySequence::NativeText)));
        button->setChecked(layout.action->isChecked());
        // Clicking the current layout's button would uncheck it; the action
        // decides, the button just mirrors it.
        QAction* action = layout.action;
        connect(button, &QToolButton::clicked, action, [button, action]() {
            action->trigger();
            button->setChecked(action->isChecked());
        });
        // Follow the action, which the menu and shortcut also drive.
        connect(layout.action, &QAction::toggled, button,
                &QToolButton::setChecked);
        row->addWidget(button);
    }
    return box;
}
