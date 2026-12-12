#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>

// What a document (document.h) needs to remember about the .tlab package it came from, so
// saving writes back what this version doesn't edit (spec §A4: "unknown keys
// are preserved on round-trip") and can copy unchanged assets raw (§A3).
struct PackageState {
    // Read from a .tlab (false: a legacy .texture, an example, or new).
    bool fromPackage = false;

    // Manifest keys this version doesn't write itself.
    QJsonObject manifestExtra;

    // thumbnail.png as last read or written: kept when a save has no new one.
    QByteArray thumbnail;

    // Asset id -> its manifest entry as read, for the name, origin and any
    // keys this version doesn't know.
    QMap<QString, QJsonObject> assetEntries;

    // The package on disk that unchanged assets can be copied from without
    // recompressing or rehashing, while its size and mtime still match.
    QString sourcePath;
    qint64 sourceSize = -1;
    QDateTime sourceModified;
    QMap<QString, QString> sourceAssetNames; // asset id -> entry name
};
