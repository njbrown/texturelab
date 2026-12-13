#pragma once

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QString>
#include <memory>

struct MeshData;

// Embedded asset bytes, content-addressed by sha256 (spec §A3, §A7.6).
//
// An asset id is "sha256:<64 hex digits>" of the asset's bytes, and the bytes
// are the original file's, never re-encoded. Because an id names exactly one
// byte string, one store serves the whole app: two documents, the clipboard
// and every undo stack can hold "asset:<id>" references to the same entry.
// Entries are kept for the session (spec §A4 "session lifetime"); what a
// document *saves* is decided at save time from what it references.
//
// Images are decoded lazily, once, and the QImage is shared.
//
// Thread-safe.
class AssetStore
{
public:
    struct Info {
        QString id;   // "sha256:…"
        // "image/png", "image/jpeg", "image/webp", "model/gltf-binary",
        // "image/vnd.radiance"
        QString mime;
        QString kind; // "image", "model" or "environment"
        qint64 size = 0;
        int width = 0;
        int height = 0;
        int bitDepth = 8; // per channel
        // Models.
        int vertexCount = 0;
        int triangleCount = 0;
    };

    static AssetStore& instance();

    // Largest image side accepted (spec §A3).
    static constexpr int kMaxImageSide = 16384;
    // Largest model or environment file accepted.
    static constexpr qint64 kMaxModelBytes = qint64(512) << 20;

    // A binary glTF model (spec §A10 phase 5), kept as it is. It must load:
    // triangles, within the vertex and triangle limits.
    QString addModelBytes(const QByteArray& bytes, QString* error = nullptr);
    // A Radiance .hdr environment, kept as it is.
    QString addEnvironmentBytes(const QByteArray& bytes, QString* error = nullptr);
    // Any file the Project panel imports: an image, a .glb or a .hdr.
    QString addFile(const QString& path, QString* error = nullptr);

    // A model's geometry, loaded once and fitted to the built-in meshes'
    // size (a radius of 2 about the origin). Null for anything else.
    std::shared_ptr<const MeshData> model(const QString& id) const;

    // `#?RADIANCE` / `#?RGBE` and a readable resolution line: its size, or
    // an invalid size.
    static QSize radianceSize(const QByteArray& bytes);

    // Adds image bytes as they are. PNG, JPEG and WebP only: what every
    // reader of the file (including browsers) can decode. Returns the id, or
    // an empty string and `error` for anything else or an image over the
    // size limit.
    QString addImageBytes(const QByteArray& bytes, QString* error = nullptr);

    // An image file picked by the user: PNG/JPEG/WebP bytes are kept as they
    // are; other formats Qt can read (TGA, TIFF, BMP, …) are converted to
    // PNG once, here.
    QString addImageFile(const QString& path, QString* error = nullptr);

    // An image that only exists decoded (legacy callers): stored as PNG.
    QString addImage(const QImage& image);

    // A legacy `data:image/…;base64,…` value. The decoded bytes are stored as
    // they are when they're PNG/JPEG/WebP, converted to PNG otherwise.
    QString addDataUri(const QString& uri, QString* error = nullptr);

    bool contains(const QString& id) const;
    QByteArray bytes(const QString& id) const;
    Info info(const QString& id) const;
    QImage image(const QString& id) const;

    // `data:<mime>;base64,…` for an asset, for legacy .texture export.
    QString dataUri(const QString& id) const;

    // For tests: forget everything.
    void clear();

    // "asset:<id>" <-> id. idFromRef returns "" for anything that isn't an
    // asset reference.
    static QString refForId(const QString& id);
    static QString idFromRef(const QString& ref);
    static bool isRef(const QString& value);

    // "sha256:<hex>" of the bytes.
    static QString idForBytes(const QByteArray& bytes);

    // The image mime type the bytes' header says, or "" if it isn't PNG, JPEG
    // or WebP.
    static QString sniffImageMime(const QByteArray& bytes);

    // File extension for an asset's entry name in a package.
    static QString extensionForMime(const QString& mime);

private:
    AssetStore() = default;

    struct Entry {
        Info info;
        QByteArray bytes;
        mutable QImage decoded;
        mutable bool decodeTried = false;
        mutable std::shared_ptr<const MeshData> mesh;
    };

    QString insert(const QByteArray& bytes, const QString& mime, QString* error);

    mutable QMutex mutex;
    QHash<QString, Entry> entries;
};
