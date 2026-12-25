#pragma once

#include "libversion.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

// One node's identity/shape change for a single version step (from -> next).
struct NodeTypeMigration {
    QString oldTypeName;
    QString newTypeName;

    // Rare: a property key that was renamed on an otherwise-equivalent
    // node. Old key -> new key. Empty for every step table that exists
    // today (see libraryversionmigrator.cpp).
    QMap<QString, QString> propertyKeyRenames;

    // Values for properties that only exist on the *new* node, set to
    // whatever reproduces the old node's look instead of the new node's
    // normal default. E.g. bevelv2 added an "invert" toggle (new-node
    // default: false) that must be `true` for a migrated bevel node to
    // match the old bevel's polarity. Only applied to nodes going through
    // this migration step — a freshly-added bevelv2 node still gets its
    // ordinary library default. Key -> value (any QJsonValue).
    QJsonObject migratedPropertyDefaults;
};

// Returns the migration table to apply when stepping from `from` to
// nextLibVersion(from). An empty vector means that step has no typeName
// changes at all (e.g. v1 -> v2 today). An entry whose two names are the same
// records a name that a different class backs from that version on.
QVector<NodeTypeMigration> migrationStepTable(LibVersion from);

// Migrates a project's raw JSON from whatever library version it declares
// up to a target version (defaults to the current one), walking one
// version step at a time. Pure data transform: only QJsonObject /
// QJsonArray / QString are touched. No Library, TextureNode, Prop, or
// OpenGL/GPU resource is created anywhere in this class.
class LibraryVersionMigrator {
public:
    explicit LibraryVersionMigrator(QJsonObject projectJson);

    LibVersion sourceVersion() const { return _source; }
    LibVersion targetVersion() const { return _target; }
    void setTargetVersion(LibVersion version) { _target = version; }

    bool needsMigration() const;

    // The chain of versions that migrate() will step into, e.g. [V2, V3]
    // when migrating a V1 file up to V3. Empty if needsMigration() is
    // false. Intended for building a human-readable "v1 -> v2 -> v3"
    // message.
    QList<LibVersion> versionsCrossed() const;

    // Returns the migrated project JSON. Does not mutate the JSON passed
    // to the constructor. Idempotent. Sets "libraryVersion" on the result
    // to libVersionToString(targetVersion()).
    QJsonObject migrate() const;

    // Display names of nodes in this file whose upgraded replacement is
    // known not to reproduce the old look exactly. Into v3: the cell family,
    // Blend in Overlay mode, Flood Fill to Color sampling from Center. Into
    // v4: a Tile Sampler with an Intensity map, or with more columns than
    // rows and anything randomised. Each name appears once. Empty if the
    // migration crosses into neither.
    QStringList nodesThatLookDifferent() const;

private:
    QJsonObject _json;
    LibVersion _source;
    LibVersion _target;

    static QJsonArray applyStep(const QJsonArray& nodes,
                                const QVector<NodeTypeMigration>& table);
    static bool looksLegacy(const QJsonObject& json);
};
