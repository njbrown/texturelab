// The GLB loader (spec §C4 "Mesh loading", §A10 phase 5): node transforms,
// every triangle primitive merged, mirrored nodes keeping their winding,
// computed normals and MikkTSpace tangents, and refusing what isn't a GLB.

#include "meshdata.h"

#include <QDir>
#include <QFile>
#include <QtTest>

namespace {
QByteArray readFile(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
QVector3D vec3(const std::vector<float>& v, int i)
{
    return QVector3D(v[i * 3], v[i * 3 + 1], v[i * 3 + 2]);
}
} // namespace

class TestMeshData : public QObject {
    Q_OBJECT

private slots:
    void loadsNodesAndComputesWhatsMissing();
    void refusesWhatIsntAGlb();
    void normalizesToTheBuiltInSize();
    void loadsSampleModels();
};

void TestMeshData::loadsNodesAndComputesWhatsMissing()
{
    const QByteArray bytes = readFile(QStringLiteral(TEXTURELAB_FIXTURES_DIR "/models/two-quads.glb"));
    QVERIFY(meshdata::looksLikeGlb(bytes));
    MeshData m;
    QString error;
    QVERIFY2(meshdata::loadGlb(bytes, &m, &error), qPrintable(error));
    // Two nodes of one quad; the LINES primitive is skipped.
    QCOMPARE(m.vertexCount(), 8);
    QCOMPARE(m.triangleCount(), 4);
    QCOMPARE(m.boundsMin, QVector3D(1, -1, 0));
    QCOMPARE(m.boundsMax, QVector3D(3, 4, 0));
    // Normals computed; the mirrored child's winding was flipped back, so
    // every triangle faces +Z.
    for (int i = 0; i < m.vertexCount(); ++i)
        QVERIFY2(qFuzzyCompare(vec3(m.normals, i).z(), 1.0f), qPrintable(QString::number(i)));
    for (size_t f = 0; f < m.indices.size(); f += 3) {
        const QVector3D a = vec3(m.positions, m.indices[f]);
        const QVector3D b = vec3(m.positions, m.indices[f + 1]);
        const QVector3D c = vec3(m.positions, m.indices[f + 2]);
        QVERIFY(QVector3D::crossProduct(b - a, c - a).z() > 0);
    }
    // MikkTSpace: the parent's tangent follows +U (+X). The mirrored
    // child's U runs along -X; its bitangent sign tells the shader.
    QVERIFY(qFuzzyCompare(m.tangents[0], 1.0f));
    for (int i = 0; i < m.vertexCount(); ++i) {
        const float w = m.tangents[i * 4 + 3];
        QVERIFY(w == 1.0f || w == -1.0f);
        const QVector3D t(m.tangents[i * 4], m.tangents[i * 4 + 1], m.tangents[i * 4 + 2]);
        QVERIFY(qAbs(t.length() - 1.0f) < 1e-4f);
    }
}

void TestMeshData::refusesWhatIsntAGlb()
{
    MeshData m;
    QString error;
    QVERIFY(!meshdata::loadGlb(QByteArray("not a model"), &m, &error));
    QVERIFY(!error.isEmpty());
    QByteArray truncated = readFile(QStringLiteral(TEXTURELAB_FIXTURES_DIR "/models/two-quads.glb"));
    truncated.chop(100);
    QVERIFY(!meshdata::looksLikeGlb(truncated)); // length says more
    QVERIFY(!meshdata::loadGlb(truncated, &m));
    // A header claiming a buffer longer than the file.
    QByteArray lying = readFile(QStringLiteral(TEXTURELAB_FIXTURES_DIR "/models/two-quads.glb"));
    lying.replace("\"byteLength\":94}", "\"byteLength\":999}");
    QVERIFY(!meshdata::loadGlb(lying, &m));
}

void TestMeshData::normalizesToTheBuiltInSize()
{
    MeshData m;
    QVERIFY(meshdata::loadGlb(readFile(QStringLiteral(TEXTURELAB_FIXTURES_DIR "/models/two-quads.glb")), &m));
    m.normalize(2.0f);
    QVERIFY(qAbs(m.radius() - 2.0f) < 1e-4f);
    QVERIFY(m.center().length() < 1e-4f);
}

// The Khronos samples, when TEXTURELAB_SAMPLE_MODELS points at a folder of
// them (not committed: several MB each).
void TestMeshData::loadsSampleModels()
{
    const QString dir = qEnvironmentVariable("TEXTURELAB_SAMPLE_MODELS");
    if (dir.isEmpty())
        QSKIP("TEXTURELAB_SAMPLE_MODELS not set");
    const auto files = QDir(dir).entryInfoList({"*.glb"});
    QVERIFY(!files.isEmpty());
    for (const auto& fi : files) {
        MeshData m;
        QString error;
        QElapsedTimer t;
        t.start();
        QVERIFY2(meshdata::loadGlb(readFile(fi.filePath()), &m, &error),
                 qPrintable(fi.fileName() + ": " + error));
        qInfo("%s: %d vertices, %d triangles, radius %.3f, %lld ms", qPrintable(fi.fileName()),
              m.vertexCount(), m.triangleCount(), m.radius(), t.elapsed());
        for (float v : m.tangents)
            QVERIFY(std::isfinite(v));
        for (float v : m.normals)
            QVERIFY(std::isfinite(v));
    }
}

QTEST_GUILESS_MAIN(TestMeshData)
#include "tst_meshdata.moc"
