#include "assetstore.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMutexLocker>
#include <QRegularExpression>

#include "meshdata.h"

AssetStore& AssetStore::instance()
{
    static AssetStore store;
    return store;
}

QString AssetStore::refForId(const QString& id)
{
    return id.isEmpty() ? QString() : QStringLiteral("asset:") + id;
}

QString AssetStore::idFromRef(const QString& ref)
{
    return isRef(ref) ? ref.mid(6) : QString();
}

bool AssetStore::isRef(const QString& value)
{
    return value.startsWith(QLatin1String("asset:sha256:"));
}

QString AssetStore::idForBytes(const QByteArray& bytes)
{
    return QStringLiteral("sha256:") +
           QString::fromLatin1(
               QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString AssetStore::sniffImageMime(const QByteArray& b)
{
    if (b.startsWith("\x89PNG\r\n\x1a\n"))
        return QStringLiteral("image/png");
    if (b.size() >= 3 && quint8(b[0]) == 0xFF && quint8(b[1]) == 0xD8 &&
        quint8(b[2]) == 0xFF)
        return QStringLiteral("image/jpeg");
    if (b.size() >= 12 && b.startsWith("RIFF") && b.mid(8, 4) == "WEBP")
        return QStringLiteral("image/webp");
    return QString();
}

QString AssetStore::extensionForMime(const QString& mime)
{
    if (mime == QLatin1String("image/png"))
        return QStringLiteral("png");
    if (mime == QLatin1String("image/jpeg"))
        return QStringLiteral("jpg");
    if (mime == QLatin1String("image/webp"))
        return QStringLiteral("webp");
    if (mime == QLatin1String("model/gltf-binary"))
        return QStringLiteral("glb");
    if (mime == QLatin1String("image/vnd.radiance"))
        return QStringLiteral("hdr");
    return QStringLiteral("bin");
}

QString AssetStore::insert(const QByteArray& bytes, const QString& mime,
                           QString* error)
{
    const QString id = idForBytes(bytes);
    {
        QMutexLocker lock(&mutex);
        if (entries.contains(id))
            return id;
    }

    // Read the header for the size without decoding the pixels.
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const QSize size = reader.size();
    if (!size.isValid() || size.isEmpty()) {
        if (error)
            *error = QStringLiteral("the image can't be read");
        return QString();
    }
    if (size.width() > kMaxImageSide || size.height() > kMaxImageSide) {
        if (error)
            *error = QStringLiteral("the image is larger than %1×%1")
                         .arg(kMaxImageSide);
        return QString();
    }

    Entry entry;
    entry.bytes = bytes;
    entry.info.id = id;
    entry.info.mime = mime;
    entry.info.kind = QStringLiteral("image");
    entry.info.size = bytes.size();
    entry.info.width = size.width();
    entry.info.height = size.height();
    // PNG keeps the per-channel bit depth in IHDR (byte 24); JPEG and lossy
    // WebP are 8-bit.
    if (mime == QLatin1String("image/png") && bytes.size() > 24)
        entry.info.bitDepth = quint8(bytes[24]) == 16 ? 16 : 8;

    QMutexLocker lock(&mutex);
    entries.insert(id, entry);
    return id;
}

QString AssetStore::addImageBytes(const QByteArray& bytes, QString* error)
{
    const QString mime = sniffImageMime(bytes);
    if (mime.isEmpty()) {
        if (error)
            *error = QStringLiteral("not a PNG, JPEG or WebP image");
        return QString();
    }
    return insert(bytes, mime, error);
}

QString AssetStore::addImage(const QImage& image)
{
    if (image.isNull())
        return QString();
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return addImageBytes(png);
}

QString AssetStore::addImageFile(const QString& path, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return QString();
    }
    const QByteArray bytes = file.readAll();
    if (!sniffImageMime(bytes).isEmpty())
        return addImageBytes(bytes, error);

    // TGA, TIFF, BMP…: readable here, but not by a browser. Convert once.
    QImage image;
    if (!image.loadFromData(bytes)) {
        if (error)
            *error = QStringLiteral("the image can't be read");
        return QString();
    }
    const QString id = addImage(image);
    if (id.isEmpty() && error)
        *error = QStringLiteral("the image can't be stored");
    return id;
}

QString AssetStore::addDataUri(const QString& uri, QString* error)
{
    const int comma = uri.indexOf(QLatin1String(";base64,"));
    if (!uri.startsWith(QLatin1String("data:")) || comma < 0) {
        if (error)
            *error = QStringLiteral("not a data URI");
        return QString();
    }
    const QByteArray bytes =
        QByteArray::fromBase64(uri.mid(comma + 8).toLatin1());
    if (!sniffImageMime(bytes).isEmpty())
        return addImageBytes(bytes, error);
    QImage image;
    if (!image.loadFromData(bytes)) {
        if (error)
            *error = QStringLiteral("the image can't be read");
        return QString();
    }
    return addImage(image);
}

QString AssetStore::addModelBytes(const QByteArray& bytes, QString* error)
{
    if (bytes.size() > kMaxModelBytes) {
        if (error)
            *error = QStringLiteral("the model is larger than %1 MB").arg(kMaxModelBytes >> 20);
        return QString();
    }
    const QString id = idForBytes(bytes);
    {
        QMutexLocker lock(&mutex);
        if (entries.contains(id))
            return id;
    }
    auto mesh = std::make_shared<MeshData>();
    QString why;
    if (!meshdata::loadGlb(bytes, mesh.get(), &why)) {
        if (error)
            *error = QStringLiteral("the model can't be used: %1").arg(why);
        return QString();
    }
    Entry entry;
    entry.bytes = bytes;
    entry.info.id = id;
    entry.info.mime = QStringLiteral("model/gltf-binary");
    entry.info.kind = QStringLiteral("model");
    entry.info.size = bytes.size();
    entry.info.vertexCount = mesh->vertexCount();
    entry.info.triangleCount = mesh->triangleCount();
    mesh->normalize();
    entry.mesh = mesh;
    QMutexLocker lock(&mutex);
    entries.insert(id, entry);
    return id;
}

QSize AssetStore::radianceSize(const QByteArray& bytes)
{
    if (!bytes.startsWith("#?RADIANCE") && !bytes.startsWith("#?RGBE"))
        return QSize();
    // Header lines up to a blank line, then "-Y <h> +X <w>".
    const int blank = bytes.indexOf("\n\n");
    if (blank < 0 || blank > 64 * 1024)
        return QSize();
    const int end = bytes.indexOf('\n', blank + 2);
    const QString line = QString::fromLatin1(bytes.mid(blank + 2, end - blank - 2)).trimmed();
    static const QRegularExpression re(QStringLiteral("^[-+]Y (\\d+) [-+]X (\\d+)$"));
    const auto m = re.match(line);
    if (!m.hasMatch())
        return QSize();
    return QSize(m.captured(2).toInt(), m.captured(1).toInt());
}

QString AssetStore::addEnvironmentBytes(const QByteArray& bytes, QString* error)
{
    const QSize size = radianceSize(bytes);
    if (!size.isValid() || size.isEmpty()) {
        if (error)
            *error = QStringLiteral("not a Radiance .hdr image");
        return QString();
    }
    if (bytes.size() > kMaxModelBytes || size.width() > kMaxImageSide ||
        size.height() > kMaxImageSide) {
        if (error)
            *error = QStringLiteral("the environment is too large");
        return QString();
    }
    const QString id = idForBytes(bytes);
    QMutexLocker lock(&mutex);
    if (entries.contains(id))
        return id;
    Entry entry;
    entry.bytes = bytes;
    entry.info.id = id;
    entry.info.mime = QStringLiteral("image/vnd.radiance");
    entry.info.kind = QStringLiteral("environment");
    entry.info.size = bytes.size();
    entry.info.width = size.width();
    entry.info.height = size.height();
    entry.info.bitDepth = 32;
    entries.insert(id, entry);
    return id;
}

QString AssetStore::addFile(const QString& path, QString* error)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix != QLatin1String("glb") && suffix != QLatin1String("hdr"))
        return addImageFile(path, error);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return QString();
    }
    if (file.size() > kMaxModelBytes) {
        if (error)
            *error = QStringLiteral("the file is larger than %1 MB").arg(kMaxModelBytes >> 20);
        return QString();
    }
    const QByteArray bytes = file.readAll();
    return suffix == QLatin1String("glb") ? addModelBytes(bytes, error)
                                          : addEnvironmentBytes(bytes, error);
}

std::shared_ptr<const MeshData> AssetStore::model(const QString& id) const
{
    QByteArray bytes;
    {
        QMutexLocker lock(&mutex);
        auto it = entries.constFind(id);
        if (it == entries.constEnd() || it->info.kind != QLatin1String("model"))
            return nullptr;
        if (it->mesh)
            return it->mesh;
        bytes = it->bytes;
    }
    auto mesh = std::make_shared<MeshData>();
    if (!meshdata::loadGlb(bytes, mesh.get()))
        return nullptr;
    mesh->normalize();
    QMutexLocker lock(&mutex);
    auto it = entries.constFind(id);
    if (it != entries.constEnd())
        it->mesh = mesh;
    return mesh;
}

bool AssetStore::contains(const QString& id) const
{
    QMutexLocker lock(&mutex);
    return entries.contains(id);
}

QByteArray AssetStore::bytes(const QString& id) const
{
    QMutexLocker lock(&mutex);
    auto it = entries.constFind(id);
    return it == entries.constEnd() ? QByteArray() : it->bytes;
}

AssetStore::Info AssetStore::info(const QString& id) const
{
    QMutexLocker lock(&mutex);
    auto it = entries.constFind(id);
    return it == entries.constEnd() ? Info() : it->info;
}

QImage AssetStore::image(const QString& id) const
{
    QMutexLocker lock(&mutex);
    auto it = entries.constFind(id);
    if (it == entries.constEnd())
        return QImage();
    if (!it->decodeTried) {
        it->decodeTried = true;
        it->decoded.loadFromData(it->bytes);
    }
    return it->decoded;
}

QString AssetStore::dataUri(const QString& id) const
{
    QMutexLocker lock(&mutex);
    auto it = entries.constFind(id);
    if (it == entries.constEnd())
        return QString();
    return QStringLiteral("data:") + it->info.mime + QStringLiteral(";base64,") +
           QString::fromLatin1(it->bytes.toBase64());
}

void AssetStore::clear()
{
    QMutexLocker lock(&mutex);
    entries.clear();
}
