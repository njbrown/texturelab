#pragma once

#include "document.h"
#include "models.h"
#include <QJsonObject>
#include <QStringList>
#include <functional>

namespace tlab {
struct ReadResult;
}

class Project
{
public:
    // Opens a .tlab or a legacy .texture, with no library upgrade. Null if it
    // can't be read; see tlab::readFile for why.
    static TextureProjectPtr loadTexture(QString path);

    // Builds the document a read file describes: one texture per graph in
    // `read` (whose JSON the caller may have migrated in place), its assets
    // and package state. Skipped node types from every texture go into
    // `skippedTypes`. `name` and `filePath` are left for the caller.
    static TextureDocumentPtr loadDocument(const tlab::ReadResult& read,
                                           QStringList* skippedTypes = nullptr);
    // Opens a file as a document, with no library upgrade. Null if it can't
    // be read.
    static TextureDocumentPtr loadDocumentFile(const QString& path);

    // Builds a project from already-parsed (and possibly migrated) JSON.
    // Used directly by MainWindow when it has run the JSON through
    // LibraryVersionMigrator before constructing any node/library objects.
    // Node typeNames the resolved library can't build are skipped; pass
    // skippedTypes to find out which, so callers can warn before a save
    // drops them for good.
    // `shaderLookup` finds the document's shader textures by id, so
    // @texture nodes get their ports and props before variables link to
    // them.
    static TextureProjectPtr loadTextureFromJson(
        QJsonObject json, QStringList* skippedTypes = nullptr,
        const std::function<TextureProjectPtr(const QString&)>& shaderLookup = {});

    // Binds every @texture node in `texture` to the shader texture it
    // refers to (rebuilding ports and props from its interface).
    static void bindShaderInstances(
        const TextureProjectPtr& texture,
        const std::function<TextureProjectPtr(const QString&)>& shaderLookup);

    // A shader texture from its shader.json and code. A definition that
    // doesn't validate is kept for the save and replaced by an empty
    // interface; the problems are in shader->loadProblems.
    static TextureProjectPtr createShaderTexture(const QJsonObject& definition,
                                                 const QString& code);

    // A legacy .texture: one JSON object, images inlined as data: URIs.
    static QByteArray saveTexture(TextureProjectPtr texture);

    // The texture as JSON with images as "asset:" references: the form the
    // package writer (package/tlab.h) starts from, and what in-app round
    // trips (library upgrade) use.
    static QJsonObject saveTextureJson(TextureProjectPtr texture);

    // The texture's signature (spec §A5 "interface"): its @graphinput
    // nodes, its output nodes and its exposed variables. Port ids are node
    // ids, parameter ids variable ids; names are labels. A cache in the
    // file: recomputed on every save and ignored on load.
    static QJsonObject textureInterface(const TextureProject& texture);
};