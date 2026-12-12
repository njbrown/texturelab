// Adversarial zips through the fuzz harness's entry point (tests/fuzz): each
// must be classified, never crash. Set TEXTURELAB_FUZZ_SEED_DIR to also write
// them out as a seed corpus for the libFuzzer build.

#include "zipinspect.h"

#include <miniz.h>

#include <QDir>
#include <QFile>
#include <QtTest>

using zipinspect::Verdict;

namespace {

struct Entry {
    QByteArray name;
    QByteArray data;
    bool store = false;
};

QByteArray makeZip(const QList<Entry>& entries)
{
    mz_zip_archive zip = {};
    if (!mz_zip_writer_init_heap(&zip, 0, 0))
        return {};
    for (const auto& e : entries)
        mz_zip_writer_add_mem(&zip, e.name.constData(), e.data.constData(),
                              e.data.size(),
                              e.store ? MZ_NO_COMPRESSION : MZ_DEFAULT_COMPRESSION);
    void* buf = nullptr;
    size_t size = 0;
    mz_zip_writer_finalize_heap_archive(&zip, &buf, &size);
    QByteArray bytes(static_cast<const char*>(buf), int(size));
    mz_zip_writer_end(&zip);
    mz_free(buf);
    return bytes;
}

QByteArray validPackage()
{
    return makeZip({{"mimetype", "application/vnd.texturelab.package+zip", true},
                    {"manifest.json", R"({"format":1,"textures":[]})"},
                    {"tex_a.graph.json", QByteArray(2000, ' ') + "{}"}});
}

// Offset of the first central-directory header (PK\1\2).
int centralDirectory(const QByteArray& zip)
{
    return zip.indexOf(QByteArray("PK\x01\x02", 4));
}

void putU32(QByteArray& b, int at, quint32 v)
{
    for (int i = 0; i < 4; ++i)
        b[at + i] = char((v >> (8 * i)) & 0xff);
}

Verdict run(const QByteArray& bytes, const zipinspect::Limits& limits = {})
{
    return zipinspect::inspect(reinterpret_cast<const uint8_t*>(bytes.constData()),
                               size_t(bytes.size()), limits);
}

} // namespace

class TestZipFuzz : public QObject {
    Q_OBJECT

    QMap<QString, QByteArray> seeds;
    void seed(const QString& name, const QByteArray& bytes) { seeds[name] = bytes; }

private slots:
    void valid();
    void notAZip();
    void truncated();
    void badNames_data();
    void badNames();
    void safeNames();
    void bomb();
    void sizeLie();
    void corruptData();
    void tooManyEntries();
    void cleanupTestCase();
};

void TestZipFuzz::valid()
{
    auto zip = validPackage();
    seed("valid.zip", zip);
    QCOMPARE(run(zip), Verdict::Ok);
}

void TestZipFuzz::notAZip()
{
    QByteArray junk(4096, '\0');
    for (int i = 0; i < junk.size(); ++i)
        junk[i] = char((i * 131 + 7) & 0xff);
    seed("junk.bin", junk);
    QCOMPARE(run(junk), Verdict::NotAZip);
    QCOMPARE(run(QByteArray()), Verdict::NotAZip);
}

void TestZipFuzz::truncated()
{
    const auto zip = validPackage();
    // Every truncation point: none may crash; none is Ok (the end-of-central-
    // directory record is at the very end).
    for (int n = 0; n < zip.size(); n += 7) {
        const auto cut = zip.left(n);
        QVERIFY(run(cut) != Verdict::Ok);
    }
    seed("truncated.zip", zip.left(zip.size() / 2));
}

void TestZipFuzz::badNames_data()
{
    QTest::addColumn<QByteArray>("name");
    QTest::newRow("parent") << QByteArray("../evil.json");
    QTest::newRow("nested parent") << QByteArray("textures/../../evil");
    QTest::newRow("folder") << QByteArray("textures/a.graph.json");
    QTest::newRow("directory entry") << QByteArray("textures/");
    QTest::newRow("dot") << QByteArray(".");
    QTest::newRow("absolute") << QByteArray("/etc/passwd");
    QTest::newRow("backslash") << QByteArray("textures\\a\\graph.json");
    QTest::newRow("drive") << QByteArray("C:evil");
    QTest::newRow("dot segment") << QByteArray("textures/./a");
    QTest::newRow("empty segment") << QByteArray("textures//a");
    QTest::newRow("control char") << QByteArray("tex\x01tures");
    QTest::newRow("space") << QByteArray("a b.png");
}

void TestZipFuzz::badNames()
{
    QFETCH(QByteArray, name);
    // miniz's writer refuses some of these names, so write a same-length
    // stand-in and patch the name bytes in both headers (no CRC covers them).
    QByteArray standIn = name;
    for (auto& c : standIn)
        if (c == '/' || c == '\\' || c == ':' || c == '.' || c < 0x20)
            c = '_';
    auto zip = makeZip({{"mimetype", "x", true}, {standIn, "data"}});
    QCOMPARE(zip.count(standIn), 2);
    zip.replace(standIn, name);
    seed("badname-" + QString(QTest::currentDataTag()).replace(' ', '-') + ".zip", zip);
    QCOMPARE(run(zip), Verdict::BadName);
}

void TestZipFuzz::safeNames()
{
    QVERIFY(zipinspect::isSafeEntryName("manifest.json"));
    QVERIFY(zipinspect::isSafeEntryName("tex_a1b2.graph.json"));
    QVERIFY(zipinspect::isSafeEntryName("tex_a1b2.thumb.png"));
    QVERIFY(zipinspect::isSafeEntryName("noise.lib.glsl"));
    QVERIFY(zipinspect::isSafeEntryName(
        "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08.png"));
    QVERIFY(zipinspect::isSafeEntryName("a..b.json"));
}

void TestZipFuzz::bomb()
{
    // 16 MB of zeros deflates to ~16 KB: a 1000:1 ratio.
    auto zip = makeZip({{"mimetype", "x", true},
                        {"bomb.bin", QByteArray(16 << 20, '\0')}});
    seed("bomb.zip", zip);
    QCOMPARE(run(zip), Verdict::BombRatio);

    // Under the ratio limit but over the size limit.
    zipinspect::Limits small;
    small.maxEntryBytes = 1000;
    QCOMPARE(run(validPackage(), small), Verdict::TooLarge);
}

void TestZipFuzz::sizeLie()
{
    // The central directory says graph.json is 10 bytes; it inflates to 2002.
    auto zip = validPackage();
    int cd = centralDirectory(zip);
    QVERIFY(cd > 0);
    // Third entry's central header: walk the chain.
    for (int i = 0; i < 2; ++i) {
        const int nameLen = quint8(zip[cd + 28]) | (quint8(zip[cd + 29]) << 8);
        const int extraLen = quint8(zip[cd + 30]) | (quint8(zip[cd + 31]) << 8);
        const int commentLen = quint8(zip[cd + 32]) | (quint8(zip[cd + 33]) << 8);
        cd += 46 + nameLen + extraLen + commentLen;
    }
    QCOMPARE(zip.mid(cd + 46, 16), QByteArray("tex_a.graph.json"));
    putU32(zip, cd + 24, 10); // uncompressed size
    seed("sizelie.zip", zip);
    const auto v = run(zip);
    QVERIFY2(v == Verdict::SizeMismatch || v == Verdict::Corrupt,
             zipinspect::toString(v));
}

void TestZipFuzz::corruptData()
{
    auto zip = makeZip({{"mimetype", "x", true},
                        {"a.json", QByteArray(5000, 'a') + "end"}});
    // Flip bytes inside the deflate stream of the second entry (just after
    // its local header + name).
    const int local = zip.indexOf(QByteArray("PK\x03\x04", 4), 10);
    QVERIFY(local > 0);
    for (int i = 0; i < 8; ++i)
        zip[local + 30 + 6 + 2 + i] = char(zip[local + 30 + 6 + 2 + i] ^ 0x5a);
    seed("corrupt.zip", zip);
    QCOMPARE(run(zip), Verdict::Corrupt);
}

void TestZipFuzz::tooManyEntries()
{
    QList<Entry> entries;
    for (int i = 0; i < 5; ++i)
        entries.append({QByteArray("e") + QByteArray::number(i), "x"});
    auto zip = makeZip(entries);
    zipinspect::Limits limits;
    limits.maxEntries = 3;
    QCOMPARE(run(zip, limits), Verdict::TooManyEntries);
}

void TestZipFuzz::cleanupTestCase()
{
    const QString dir = qEnvironmentVariable("TEXTURELAB_FUZZ_SEED_DIR");
    if (dir.isEmpty())
        return;
    QDir().mkpath(dir);
    for (auto it = seeds.begin(); it != seeds.end(); ++it) {
        QFile f(QDir(dir).filePath(it.key()));
        if (f.open(QIODevice::WriteOnly))
            f.write(it.value());
    }
}

QTEST_MAIN(TestZipFuzz)
#include "tst_zipfuzz.moc"
