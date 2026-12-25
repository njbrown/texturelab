#pragma once

#include <QString>

class Library;

// Contiguous, ordered library versions. Adding a new version means: add the
// enum value here, move kCurrentLibVersion, extend createLibraryForVersion(),
// and add a migration step table in libraryversionmigrator.cpp.
enum class LibVersion { V1 = 0, V2 = 1, V3 = 2, V4 = 3 };

constexpr LibVersion kCurrentLibVersion = LibVersion::V4;

LibVersion currentLibVersion();

// Parses "v1".."v4" (case-insensitive). Unrecognized/empty strings fall
// back to currentLibVersion().
LibVersion libVersionFromString(const QString& str);
// False for strings libVersionFromString doesn't recognise (e.g. a file
// saved by a newer TextureLab), which it would otherwise map to current.
bool isKnownLibVersionString(const QString& str);
QString libVersionToString(LibVersion version);

bool hasNextLibVersion(LibVersion version);
LibVersion nextLibVersion(LibVersion version);

// Returns the node library that should be used to load/edit a project at
// the given version. V1 and V2 currently share createLibraryV2() since the
// v1->v2 step never removed or renamed anything. The caller owns it.
Library* createLibraryForVersion(LibVersion version);

// The node library for a version, shared by every project at that version.
// Built on first use and never freed: a library is a read-only table of
// node factories, and projects, their copies and the widgets showing them
// keep plain pointers to it. Safe to call from any thread.
Library* libraryForVersion(LibVersion version);

// Whether graphs at this version can use other textures (shaders, graph
// textures) as nodes and have Graph Input ports. New in v4 (0.5.0): older
// graphs keep exactly the nodes they had and get them by upgrading. v4 also
// has its own Tile Sampler and Map Range and adds Strands (libv4.h).
bool libVersionHasTextureNodes(const QString& libraryVersion);
