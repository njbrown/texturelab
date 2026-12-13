#pragma once

// The Scene panel (spec §C5.2): the active presentation scene as an
// outliner. Camera, Environment, Post, Lights and Objects; selecting one
// shows its settings in Properties. The picker switches scenes, and the
// menus add scenes and lights. Every change is an undoable command on the
// document's stack.

#include "document.h"
#include "widgets/properties/propertieswidget.h"

#include <QWidget>

class QComboBox;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class QUndoStack;

class ScenePanel : public QWidget {
    Q_OBJECT

public:
    explicit ScenePanel(QWidget* parent = nullptr);

    void setDocument(const TextureDocumentPtr& document, QUndoStack* documentStack);
    // Rebuilds from the document, keeping the selection.
    void refresh();

    // Selects an item (and shows it in Properties).
    void select(SceneItemKind kind, const QString& id = QString());

    // The first time the Presentation layout opens a document that has only
    // the implicit Preview: adds a Default Studio scene and makes it active.
    void ensurePresentationScene();

signals:
    // Show this item of the active scene in Properties.
    void itemSelected(SceneItemKind kind, const QString& id);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void edit(const QString& text, const std::function<void(PresentationScene&)>& change);
    void addScene(const PresentationScene& from, const QString& name);
    void addLight(SceneLight::Type type);
    void deleteSelectedLight();
    void addFloor();
    // A built-in mesh ("builtin:…") or a project model ("asset:…").
    void addObject(const QString& mesh, const QString& name);
    void duplicateObject(const QString& id);
    void addCameraBookmark();
    void lookThrough(const QString& cameraId);
    // Deletes the selected light, object, camera or floor.
    void deleteSelected();
    void renameScene();
    void showContextMenu(const QPoint& pos);
    void onItemChanged(QTreeWidgetItem* item);
    void emitSelection();

    TextureDocumentPtr document;
    QUndoStack* stack = nullptr;

    QComboBox* picker;
    QToolButton* sceneMenuButton;
    QToolButton* addButton;
    QTreeWidget* tree;
    bool rebuilding = false;
};
