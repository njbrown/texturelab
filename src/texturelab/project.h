#pragma once

#include "document.h"
#include "models.h"
#include <QJsonObject>
#include <QStringList>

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
    static TextureProjectPtr loadTextureFromJson(QJsonObject json,
                                                 QStringList* skippedTypes = nullptr);

    // A legacy .texture: one JSON object, images inlined as data: URIs.
    static QByteArray saveTexture(TextureProjectPtr texture);

    // The texture as JSON with images as "asset:" references: the form the
    // package writer (package/tlab.h) starts from, and what in-app round
    // trips (library upgrade) use.
    static QJsonObject saveTextureJson(TextureProjectPtr texture);
};