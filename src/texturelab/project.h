#pragma once

#include "models.h"
#include <QJsonObject>
#include <QStringList>

class Project
{
public:
    // Opens a .tlab or a legacy .texture, with no library upgrade. Null if it
    // can't be read; see tlab::readFile for why.
    static TextureProjectPtr loadTexture(QString path);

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