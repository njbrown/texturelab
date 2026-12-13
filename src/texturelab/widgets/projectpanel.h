#pragma once

// The Project panel (spec §A8): everything the open file holds, as a tree.
// M2 has two sections, Textures and Images. The panel only shows the
// document and asks for changes; MainWindow turns requests into undoable
// document commands.

#include "document.h"

#include <QHash>
#include <QImage>
#include <QWidget>

class QLineEdit;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

class ProjectPanel : public QWidget {
    Q_OBJECT

public:
    // Drag payload of an image item: its asset id.
    static constexpr const char* kAssetMime = "application/x-texturelab-asset";
    // A shader texture dragged into a graph: its texture id.
    // A texture dragged to a graph to use as a node: its id.
    static constexpr const char* kShaderMime = "application/x-texturelab-shader";

    explicit ProjectPanel(QWidget* parent = nullptr);

    void setDocument(const TextureDocumentPtr& document);
    void setActiveTexture(const TextureProjectPtr& texture);
    // A small render of the texture, shown next to its name.
    void setTextureThumbnail(const TextureProjectPtr& texture, const QImage& image);

    // Rebuilds from the document. Cheap; called when it changes.
    void refresh();

    // Starts editing the texture's name in place (after "New Texture").
    void editTextureName(const TextureProjectPtr& texture);

signals:
    void textureActivated(const TextureProjectPtr& texture);
    void newTextureRequested();
    void renameTextureRequested(const TextureProjectPtr& texture, const QString& name);
    void duplicateTextureRequested(const TextureProjectPtr& texture);
    void deleteTextureRequested(const TextureProjectPtr& texture);
    void entryTextureRequested(const TextureProjectPtr& texture);

    // Empty: ask the user which files.
    void importImagesRequested(const QStringList& paths);
    void renameImageRequested(const QString& assetId, const QString& name);
    void replaceImageRequested(const QString& assetId);
    void deleteImagesRequested(const QStringList& assetIds);
    void removeUnusedRequested();
    void exportImageRequested(const QString& assetId);
    void revealUsagesRequested(const QString& assetId);
    // A model or environment: use it in the active scene's 3D view.
    void useInSceneRequested(const QString& assetId);

    // Shared shader libraries (§B3.4), by name.
    void shaderLibraryActivated(const QString& name);
    void newShaderLibraryRequested();
    void renameShaderLibraryRequested(const QString& from, const QString& to);
    void deleteShaderLibraryRequested(const QString& name);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool canDelete(const TextureProjectPtr& texture) const;
    void showContextMenu(const QPoint& pos);
    void applyFilter();
    void onItemChanged(QTreeWidgetItem* item, int column);
    QStringList selectedAssetIds() const;
    TextureProjectPtr textureFor(const QTreeWidgetItem* item) const;
    QString assetFor(const QTreeWidgetItem* item) const;
    QString libraryFor(const QTreeWidgetItem* item) const;
    void saveCollapsed();

    TextureDocumentPtr document;
    TextureProjectPtr active;
    QHash<QString, QImage> thumbnails; // texture id -> render

    QLineEdit* search;
    QTreeWidget* tree;
    QTreeWidgetItem* texturesSection = nullptr;
    QTreeWidgetItem* imagesSection = nullptr;
    QTreeWidgetItem* librariesSection = nullptr;
    QTreeWidgetItem* modelsSection = nullptr;
    QTreeWidgetItem* environmentsSection = nullptr;
    QToolButton* removeUnusedButton;
    bool rebuilding = false;
};
