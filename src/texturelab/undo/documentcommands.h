#pragma once

// Undo commands for the document stack (spec §A7.5): adding, removing and
// renaming textures, and the Project panel's asset operations. Each texture
// has its own stack for graph edits; these live on the document's.
//
// Commands only change the TextureDocument. MainWindow and the Project panel
// follow its signals, so undo and redo update the UI the same way the first
// run does.

#include "document.h"

#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QUndoCommand>
#include <optional>

class AddTextureCommand : public QUndoCommand {
public:
    AddTextureCommand(TextureDocumentPtr doc, TextureProjectPtr texture, int index,
                      const QString& text = QStringLiteral("Add Texture"));
    void redo() override;
    void undo() override;

private:
    TextureDocumentPtr doc;
    TextureProjectPtr texture;
    int index;
};

class RemoveTextureCommand : public QUndoCommand {
public:
    RemoveTextureCommand(TextureDocumentPtr doc, TextureProjectPtr texture);
    void redo() override;
    void undo() override;

private:
    TextureDocumentPtr doc;
    TextureProjectPtr texture;
    int index = 0;
    bool wasEntry = false;
};

class RenameTextureCommand : public QUndoCommand {
public:
    RenameTextureCommand(TextureDocumentPtr doc, TextureProjectPtr texture,
                         const QString& name);
    void redo() override;
    void undo() override;

private:
    TextureDocumentPtr doc;
    TextureProjectPtr texture;
    QString oldName, newName;
};

class SetEntryTextureCommand : public QUndoCommand {
public:
    SetEntryTextureCommand(TextureDocumentPtr doc, const QString& textureId);
    void redo() override;
    void undo() override;

private:
    TextureDocumentPtr doc;
    QString oldId, newId;
};

// Base for commands that change manifest asset entries: remembers what each
// touched entry was, so undo puts back exactly that (or its absence).
class AssetEntriesCommand : public QUndoCommand {
protected:
    explicit AssetEntriesCommand(TextureDocumentPtr doc) : doc(std::move(doc)) {}
    // Records the entry as it is now, the first time `id` is touched.
    void remember(const QString& id);
    void restoreEntries();

    TextureDocumentPtr doc;
    QList<QPair<QString, std::optional<QJsonObject>>> before;
};

// Adds assets the user imported on purpose (origin "project", spec §A4).
// The bytes must already be in the AssetStore.
class ImportAssetsCommand : public AssetEntriesCommand {
public:
    // id -> display name
    ImportAssetsCommand(TextureDocumentPtr doc,
                        const QList<QPair<QString, QString>>& assets);
    void redo() override;
    void undo() override;

private:
    QList<QPair<QString, QString>> assets;
};

class RenameAssetCommand : public AssetEntriesCommand {
public:
    RenameAssetCommand(TextureDocumentPtr doc, const QString& id, const QString& name);
    void redo() override;
    void undo() override;

private:
    QString id, name;
};

// Replace…: every use of `oldId` now refers to `newId` (whose bytes are
// already in the store), and the new asset takes over the old one's name and
// origin.
class ReplaceAssetCommand : public AssetEntriesCommand {
public:
    ReplaceAssetCommand(TextureDocumentPtr doc, const QString& oldId,
                        const QString& newId, const QString& newName);
    void redo() override;
    void undo() override;

private:
    QString oldId, newId, newName;
    QList<AssetRefSite> sites;
    QStringList oldRefs;
};

// Deletes assets from the project. Uses are cleared (set to no image) when
// there are any; "Remove unused" passes assets with none.
class RemoveAssetsCommand : public AssetEntriesCommand {
public:
    RemoveAssetsCommand(TextureDocumentPtr doc, const QStringList& ids,
                        const QString& text);
    void redo() override;
    void undo() override;

private:
    QStringList ids;
    QList<AssetRefSite> sites;
    QStringList oldRefs;
};

// --- presentation scenes ----------------------------------------------------

// Any change to a scene, as before/after snapshots (a scene is small).
// Consecutive edits of the same scene with the same `mergeKey` merge, so a
// slider drag is one step. Editing the implicit Preview makes it a real,
// saved scene; undo makes it implicit again.
class SceneEditCommand : public QUndoCommand {
public:
    SceneEditCommand(TextureDocumentPtr doc, ScenePtr scene, PresentationScene before,
                     PresentationScene after, const QString& text,
                     const QString& mergeKey = QString());
    void redo() override;
    void undo() override;
    int id() const override { return mergeKey.isEmpty() ? -1 : 0x5ce1; }
    bool mergeWith(const QUndoCommand* other) override;

private:
    TextureDocumentPtr doc;
    ScenePtr scene;
    PresentationScene before, after;
    QString mergeKey;
};

// Sets or removes (empty `png`) a scene's saved render, the file's gallery
// cover. An implicit Preview becomes a saved scene, so the cover is kept.
class SceneCoverCommand : public QUndoCommand {
public:
    SceneCoverCommand(TextureDocumentPtr doc, ScenePtr scene, QByteArray png);
    void redo() override;
    void undo() override;

private:
    TextureDocumentPtr doc;
    ScenePtr scene;
    QByteArray before, after;
    bool wasImplicit;
};

// Adds a scene and makes it the active one; undo restores the previous one.
class AddSceneCommand : public QUndoCommand {
public:
    AddSceneCommand(TextureDocumentPtr doc, ScenePtr scene, int index,
                    const QString& text = QStringLiteral("Add Scene"));
    void redo() override;
    void undo() override;

private:
    TextureDocumentPtr doc;
    ScenePtr scene;
    ScenePtr previousActive;
    int index;
};

class RemoveSceneCommand : public QUndoCommand {
public:
    RemoveSceneCommand(TextureDocumentPtr doc, ScenePtr scene);
    void redo() override;
    void undo() override;

private:
    TextureDocumentPtr doc;
    ScenePtr scene;
    int index = 0;
    bool wasActive = false;
    // The Preview put in place of the last scene, removed again by undo.
    ScenePtr placeholder;
};

// A shader texture's code, as compiled (spec §B5 "Undo"): one step per
// compile, merging with the previous one within the 1 s window, so typing
// with auto-compile on doesn't fill the history.
class ShaderCodeCommand : public QUndoCommand {
public:
    ShaderCodeCommand(TextureDocumentPtr doc, TextureProjectPtr shader,
                      const QString& before, const QString& after);
    void redo() override;
    void undo() override;
    int id() const override { return 0x5c0d; }
    bool mergeWith(const QUndoCommand* other) override;

private:
    TextureDocumentPtr doc;
    TextureProjectPtr shader;
    QString before, after;
    qint64 editedAt;
};

// A shader texture's interface (shader.json). Every node using it rebuilds
// its ports and props; undo puts them back, healing any drift. Edits with
// the same non-empty merge key (typing a label) merge within the window.
class ShaderDefinitionCommand : public QUndoCommand {
public:
    ShaderDefinitionCommand(TextureDocumentPtr doc, TextureProjectPtr shader,
                            const ShaderDefinition& before,
                            const ShaderDefinition& after, const QString& text,
                            const QString& mergeKey = QString());
    void redo() override;
    void undo() override;
    int id() const override { return mergeKey.isEmpty() ? -1 : 0x5cde; }
    bool mergeWith(const QUndoCommand* other) override;

private:
    TextureDocumentPtr doc;
    TextureProjectPtr shader;
    ShaderDefinition before, after;
    QString mergeKey;
    qint64 editedAt;
};

// Shared shader libraries (spec §B3.4). Each edit re-resolves the shaders
// that include the library, so they recompile on redo and undo alike.
class AddShaderLibraryCommand : public QUndoCommand {
public:
    AddShaderLibraryCommand(TextureDocumentPtr doc, int index, const ShaderLibrary& library);
    void redo() override;
    void undo() override;

private:
    TextureDocumentPtr doc;
    int index;
    ShaderLibrary library;
};

class RemoveShaderLibraryCommand : public QUndoCommand {
public:
    RemoveShaderLibraryCommand(TextureDocumentPtr doc, const QString& name);
    void redo() override;
    void undo() override;

private:
    TextureDocumentPtr doc;
    int index = 0;
    ShaderLibrary library;
};

// Renames it and every include of it; undo renames back.
class RenameShaderLibraryCommand : public QUndoCommand {
public:
    RenameShaderLibraryCommand(TextureDocumentPtr doc, const QString& from, const QString& to);
    void redo() override;
    void undo() override;

private:
    TextureDocumentPtr doc;
    QString from, to;
};

// A library's code, merging within the window like ShaderCodeCommand.
class ShaderLibraryCodeCommand : public QUndoCommand {
public:
    ShaderLibraryCodeCommand(TextureDocumentPtr doc, const QString& name,
                             const QString& before, const QString& after);
    void redo() override;
    void undo() override;
    int id() const override { return 0x5c1b; }
    bool mergeWith(const QUndoCommand* other) override;

private:
    TextureDocumentPtr doc;
    QString name, before, after;
    qint64 editedAt;
};

class ShaderLibraryIncludesCommand : public QUndoCommand {
public:
    ShaderLibraryIncludesCommand(TextureDocumentPtr doc, const QString& name,
                                 const QStringList& before, const QStringList& after);
    void redo() override;
    void undo() override;

private:
    TextureDocumentPtr doc;
    QString name;
    QStringList before, after;
};
