#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>

// What a document needs to remember about the .tlab package it came from, so
// saving writes back what this version doesn't edit (spec §A4: "unknown keys
// are preserved on round-trip") and can copy unchanged assets raw (§A3).
struct PackageState {
    // Read from a .tlab (false: a legacy .texture, an example, or new).
    bool fromPackage = false;

    // This texture's id in the package ("tex_…"). Made up on first save.
    QString textureId;

    // Manifest keys this version doesn't write itself.
    QJsonObject manifestExtra;
    // Keys on this texture's manifest entry other than id/name/path.
    QJsonObject textureEntryExtra;

    // Asset id -> its manifest entry as read, for the name, origin and any
    // keys this version doesn't know.
    QMap<QString, QJsonObject> assetEntries;

    // Textures in the file other than the one being edited. Multi-texture
    // editing is M2 (spec §A10 phase 2); until then they're written back
    // untouched, with their manifest entry, and their assets are kept.
    struct OtherTexture {
        QJsonObject entry;
        QByteArray graph; // the graph JSON bytes as read
    };
    QList<OtherTexture> otherTextures;

    // The package on disk that unchanged assets can be copied from without
    // recompressing or rehashing, while its size and mtime still match.
    QString sourcePath;
    qint64 sourceSize = -1;
    QDateTime sourceModified;
    QMap<QString, QString> sourceAssetNames; // asset id -> entry name
};
