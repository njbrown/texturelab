#include "libraryversionmigrator.h"

#include <QSet>
#include <QVariant>

namespace {

// v2 -> v3. The only non-empty step table that exists today. Every other
// v2 typeName resolves to the same class in v3 and needs no entry here —
// only the typeNames that were actually removed, renamed, or silently
// swapped for a different implementation are listed.
//
// No propertyKeyRenames are needed for any of these: the existing
// node-load loop (Project::loadTextureFromJson) already applies JSON
// properties by key and skips anything the target node doesn't have,
// which reproduces "copy matching props, drop the rest, default the new
// ones" without any extra code here.
const QVector<NodeTypeMigration>& v2ToV3Table()
{
    static const QVector<NodeTypeMigration> table = {
        {"floodfill", "floodfillv2", {}},
        {"floodfillsampler", "floodfillv2sampler", {}},
        {"floodfilltobbox", "floodfillv2tobbox", {}},
        {"floodfilltocolor", "floodfillv2tocolor", {}},
        {"floodfilltogradient", "floodfillv2togradient", {}},
        {"floodfilltorandomcolor", "floodfillv2torandomcolor", {}},
        {"floodfilltorandomintensity", "floodfillv2torandomintensity", {}},
        // bevelv2 added "invert" and "scaleInvariant" toggles that don't
        // exist on the old bevel node. Their library defaults (false,
        // true) are tuned for new nodes; a migrated node needs the
        // opposite of both to reproduce the old node's look: old bevel's
        // output polarity was flipped relative to bevelv2's, and old
        // bevel always worked in raw pixel distance (not normalized
        // against texture resolution).
        {"bevel", "bevelv2", {}, QJsonObject{
            {"invert", true},
            {"scaleInvariant", false},
        }},
        {"perlin3d", "perlinnoise3d", {}},
        {"blend", "blend", {}},       // same name, new class (BlendV3Node)
        {"cell", "cell", {}},         // same name, new class (CellV3Node)
        {"linecell", "linecell", {}}, // same name, new class (LineCellV3Node)
        {"solidcell", "solidcell", {}}, // same name, new class (SolidCellV3Node)
    };
    return table;
}

// v3 -> v4. Nothing was removed or renamed; these names are backed by a new
// class in v4. Both new classes read the old properties unchanged:
//  - maprange only gained "clamp", off by default, so it renders the same.
//  - tilesampler keeps its layout but tiles properly, and reads its Intensity
//    map somewhere else (see nodesThatLookDifferent()). It also gained
//    "smooth", on by default; an upgraded node gets it off.
//  - bevelv2 gained "tiling", on by default; an upgraded node gets it off.
//  - distancetransform gained "tiling" the same way.
//  - stripes gained "smooth", on by default; an upgraded node gets it off.
//  - directionalscratches gained an "Any" angle; nothing to migrate.
const QVector<NodeTypeMigration>& v3ToV4Table()
{
    static const QVector<NodeTypeMigration> table = {
        // Same name, new class (TileSamplerV4Node). It smooths a stamp that
        // is drawn small; an upgraded node keeps reading one point of it, as
        // the v2 node did.
        {"tilesampler", "tilesampler", {}, QJsonObject{
            {"smooth", false},
        }},
        {"maprange", "maprange", {}},       // same name, new class (MapRangeV4Node)
        // Same name, new class (BevelV4Node). It measures round the tile's
        // edges; an upgraded node keeps to the image, as the v3 node did.
        {"bevelv2", "bevelv2", {}, QJsonObject{
            {"tiling", false},
        }},
        // Same name, new class (DistanceTransformV4Node): the same, for the
        // distance field.
        {"distancetransform", "distancetransform", {}, QJsonObject{
            {"tiling", false},
        }},
        // Same name, new class (StripesV4Node). It draws its edges smooth; an
        // upgraded node keeps the hard step the v2 node drew.
        {"stripes", "stripes", {}, QJsonObject{
            {"smooth", false},
        }},
        // Same name, new class (DirectionalScratchesV4Node): the four fixed
        // angles are unchanged, "Any" is new.
        {"directionalscratches", "directionalscratches", {}},
    };
    return table;
}

} // namespace

QVector<NodeTypeMigration> migrationStepTable(LibVersion from)
{
    switch (from) {
    case LibVersion::V1:
        return {}; // v1 -> v2 is purely additive, nothing to migrate
    case LibVersion::V2:
        return v2ToV3Table();
    case LibVersion::V3:
        return v3ToV4Table();
    case LibVersion::V4:
        return {}; // current version: no further step
    }
    return {};
}

LibraryVersionMigrator::LibraryVersionMigrator(QJsonObject projectJson)
    : _json(std::move(projectJson)), _target(currentLibVersion())
{
    auto versionStr = _json["libraryVersion"].toString();
    if (!versionStr.isEmpty())
        _source = libVersionFromString(versionStr);
    else
        // Every writer since v3 records its version, so a file without one
        // predates v4: v2 if it has nodes v3 renamed, else v3 at the latest.
        _source = looksLegacy(_json) ? LibVersion::V2 : LibVersion::V3;
}

bool LibraryVersionMigrator::needsMigration() const
{
    return _source != _target;
}

QList<LibVersion> LibraryVersionMigrator::versionsCrossed() const
{
    QList<LibVersion> chain;
    for (LibVersion v = _source; v != _target; v = nextLibVersion(v))
        chain.append(nextLibVersion(v));
    return chain;
}

QJsonObject LibraryVersionMigrator::migrate() const
{
    QJsonObject result = _json;
    QJsonArray nodes = result["nodes"].toArray();

    for (LibVersion v = _source; v != _target; v = nextLibVersion(v))
        nodes = applyStep(nodes, migrationStepTable(v));

    result["nodes"] = nodes;
    result["libraryVersion"] = libVersionToString(_target);
    return result;
}

QJsonArray LibraryVersionMigrator::applyStep(
    const QJsonArray& nodes, const QVector<NodeTypeMigration>& table)
{
    if (table.isEmpty())
        return nodes;

    QJsonArray result;
    for (const auto& item : nodes) {
        auto nodeObj = item.toObject();
        auto typeName = nodeObj["typeName"].toString();

        for (const auto& entry : table) {
            if (entry.oldTypeName != typeName)
                continue;

            nodeObj["typeName"] = entry.newTypeName;

            if (!entry.propertyKeyRenames.isEmpty() ||
                !entry.migratedPropertyDefaults.isEmpty()) {
                auto props = nodeObj["properties"].toObject();

                for (auto it = entry.propertyKeyRenames.begin();
                     it != entry.propertyKeyRenames.end(); ++it) {
                    if (props.contains(it.key())) {
                        props[it.value()] = props[it.key()];
                        props.remove(it.key());
                    }
                }

                for (auto it = entry.migratedPropertyDefaults.begin();
                     it != entry.migratedPropertyDefaults.end(); ++it) {
                    props[it.key()] = it.value();
                }

                nodeObj["properties"] = props;
            }
            break;
        }

        result.append(nodeObj);
    }
    return result;
}

bool LibraryVersionMigrator::looksLegacy(const QJsonObject& json)
{
    auto nodes = json["nodes"].toArray();
    for (const auto& item : nodes) {
        auto typeName = item.toObject()["typeName"].toString();
        for (const auto& entry : v2ToV3Table()) {
            // Entries where oldTypeName == newTypeName (blend, cell,
            // linecell, solidcell) only changed which class backs that
            // name — the name itself is just as valid in a current-version
            // file, so it can't be used as a legacy signal. Only count
            // typeNames that were actually removed/renamed.
            if (entry.oldTypeName == entry.newTypeName)
                continue;
            if (entry.oldTypeName == typeName)
                return true;
        }
    }
    return false;
}

QStringList LibraryVersionMigrator::nodesThatLookDifferent() const
{
    const auto crossed = versionsCrossed();
    const bool intoV3 = crossed.contains(LibVersion::V3);
    const bool intoV4 = crossed.contains(LibVersion::V4);
    if (!intoV3 && !intoV4)
        return {};

    // Enum props are stored as their index.
    constexpr int kBlendOverlay = 7;     // v1/v2 Blend "type"
    constexpr int kFloodFillCenter = 1;  // v2 Flood Fill to Color "source"

    QStringList names;
    auto add = [&names](const QString& name) {
        if (!names.contains(name))
            names.append(name);
    };

    // v4's Tile Sampler keeps a graph's layout, and tiles where v2's didn't,
    // which is the point of upgrading. Two things move what was there:
    //  - the Intensity map is read at each instance, not half a tile away;
    //  - with more columns than rows, instances that shared their random
    //    values (rotation, position, intensity, scale) no longer do.
    QSet<QString> intensityMapped;
    if (intoV4) {
        for (const auto& item : _json["connections"].toArray()) {
            const auto c = item.toObject();
            if (c["rightNodeInput"].toString() == QLatin1String("intensity"))
                intensityMapped.insert(c["rightNodeId"].toString());
        }
    }
    // Numbers are saved as numbers or, by older writers, as strings.
    auto number = [](const QJsonObject& props, const char* key, double fallback) {
        const auto v = props.value(QLatin1String(key));
        if (v.isUndefined() || v.isNull())
            return fallback;
        bool ok = false;
        const double d = v.toVariant().toDouble(&ok);
        return ok ? d : fallback;
    };

    for (const auto& item : _json["nodes"].toArray()) {
        const auto node = item.toObject();
        const auto type = node["typeName"].toString();
        const auto props = node["properties"].toObject();

        if (intoV3) {
            if (type == "cell")
                add("Cell");
            else if (type == "linecell")
                add("Line Cell");
            else if (type == "solidcell")
                add("Solid Cell");
            else if (type == "blend" && props["type"].toInt() == kBlendOverlay)
                add("Blend (Overlay)");
            else if (type == "floodfilltocolor" &&
                     props["source"].toInt() == kFloodFillCenter)
                add("Flood Fill to Color (Center)");
        }

        if (intoV4 && type == "tilesampler") {
            if (intensityMapped.contains(node["id"].toString()))
                add("Tile Sampler (Intensity map)");
            const bool randomised = number(props, "rotRand", 0) > 0 ||
                                    number(props, "posRand", 0) > 0 ||
                                    number(props, "intensityRand", 0) > 0 ||
                                    number(props, "scaleRand", 0) > 0;
            if (randomised && number(props, "columns", 8) > number(props, "rows", 8))
                add("Tile Sampler (more columns than rows)");
        }
    }
    return names;
}
