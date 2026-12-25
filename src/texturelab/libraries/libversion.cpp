#include "libversion.h"
#include "library.h"

LibVersion currentLibVersion() { return kCurrentLibVersion; }

LibVersion libVersionFromString(const QString& str)
{
    auto s = str.trimmed().toLower();
    if (s == "v1")
        return LibVersion::V1;
    if (s == "v2")
        return LibVersion::V2;
    if (s == "v3")
        return LibVersion::V3;
    if (s == "v4")
        return LibVersion::V4;

    return currentLibVersion();
}

bool isKnownLibVersionString(const QString& str)
{
    auto s = str.trimmed().toLower();
    return s == "v1" || s == "v2" || s == "v3" || s == "v4";
}

QString libVersionToString(LibVersion version)
{
    switch (version) {
    case LibVersion::V1: return "v1";
    case LibVersion::V2: return "v2";
    case LibVersion::V3: return "v3";
    case LibVersion::V4: return "v4";
    }
    return "v4";
}

bool hasNextLibVersion(LibVersion version)
{
    return version != currentLibVersion();
}

LibVersion nextLibVersion(LibVersion version)
{
    return static_cast<LibVersion>(static_cast<int>(version) + 1);
}

Library* libraryForVersion(LibVersion version)
{
    // Function-local statics: initialised once, thread-safely. V1 and V2
    // build the same library, so they share one.
    switch (version) {
    case LibVersion::V1:
    case LibVersion::V2: {
        static Library* const v2 = createLibraryV2();
        return v2;
    }
    case LibVersion::V3: {
        static Library* const v3 = createLibraryV3();
        return v3;
    }
    case LibVersion::V4:
        break;
    }
    static Library* const v4 = createLibraryV4();
    return v4;
}

Library* createLibraryForVersion(LibVersion version)
{
    switch (version) {
    case LibVersion::V1:
    case LibVersion::V2:
        return createLibraryV2();
    case LibVersion::V3:
        return createLibraryV3();
    case LibVersion::V4:
        return createLibraryV4();
    }
    return createLibraryV4();
}

bool libVersionHasTextureNodes(const QString& libraryVersion)
{
    return isKnownLibVersionString(libraryVersion) &&
           libVersionFromString(libraryVersion) >= LibVersion::V4;
}
