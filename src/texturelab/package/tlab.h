#pragma once

// The .tlab project package (spec Part A): a flat zip holding a manifest,
// texture graphs and content-addressed assets.
//
// Reading hands back the entry texture's graph JSON, in the shape
// Project::loadTextureFromJson takes, plus the PackageState that lets the
// save write back everything this version doesn't edit. The caller decides
// about library upgrades in between, exactly as for a legacy .texture.

#include "models.h"
#include "package/packagestate.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace tlab {

inline const char kMimeType[] = "application/vnd.texturelab.project+zip";
inline const char kFormatName[] = "texturelab.project";
constexpr int kFormatVersion = 1;

// Format features this version can read (spec §A4.1). None yet: M1 ships the
// gate itself, so that it refuses the files later versions write.
QStringList knownFeatures();

enum class FileKind { Unknown, Package, LegacyJson };

// PK\x03\x04 is a package; "{" after an optional BOM and whitespace is a
// legacy .texture (spec §A3 "Format detection").
FileKind sniff(const QByteArray& head);

struct ReadResult {
    bool ok = false;
    // For the user: why the file can't be opened.
    QString error;
    // The texture to open, as JSON for Project::loadTextureFromJson. For a
    // package it already carries the manifest's export settings.
    QJsonObject graph;
    // The texture's name in the package ("" for legacy files).
    QString name;
    PackageState package;
};

// Opens a .tlab or a legacy .texture, telling them apart by content.
ReadResult readFile(const QString& path);
ReadResult readBytes(const QByteArray& bytes);

struct WriteResult {
    bool ok = false;
    QString error;
    QByteArray bytes;
    // References the store has no bytes for (a hand-edited file, say). They
    // stay in the graph but no asset is written for them.
    QStringList missingAssets;
    // Asset id -> entry name, for markSaved().
    QMap<QString, QString> assetNames;
};

// Serializes `texture` as a package. `thumbnailPng` becomes thumbnail.png
// when not empty. Unused "auto" assets are left out (spec §A4); assets that
// haven't changed since the package was read are copied raw from it.
WriteResult write(const TextureProjectPtr& texture, const QByteArray& thumbnailPng,
                  const QString& appVersion);

// After `result.bytes` is safely on disk at `path`: the next save copies
// assets from there.
void markSaved(PackageState& package, const QString& path, const WriteResult& result);

// "tex_" + 8 random lowercase hex digits.
QString newTextureId();

// Every "asset:sha256:…" string anywhere in `value`.
void collectAssetRefs(const QJsonValue& value, QSet<QString>& ids);

// `json` with every asset reference replaced by a data: URI, for a legacy
// .texture. References the store can't resolve become "".
QJsonValue inlineAssets(const QJsonValue& json);

} // namespace tlab
