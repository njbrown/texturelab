// The M0 dependencies are built, linked and behave: miniz (zip for .tlab),
// MikkTSpace (tangents), glslang (WebGL2-limit validation of user shaders).
// Nothing in the app uses them yet (spec M0 item 3); these keep them honest
// until it does.

#include "shaders/glslvalidator.h"

#include <miniz.h>
#include <mikktspace.h>

#include <QtTest>
#include <cmath>
#include <vector>

class TestDependencies : public QObject {
    Q_OBJECT

private slots:
    void minizRoundTrip();
    void mikktspaceQuad();
    void glslangAcceptsValidEs300();
    void glslangReportsErrorsWithLines();
    void glslangEnforcesDrawBufferLimit();
    void glslangRejectsDesktopOnlyGlsl();
};

void TestDependencies::minizRoundTrip()
{
    mz_zip_archive zip = {};
    QVERIFY(mz_zip_writer_init_heap(&zip, 0, 0));
    const QByteArray mimetype = "application/vnd.texturelab.package+zip";
    const QByteArray graph = QByteArray(4096, 'x');
    QVERIFY(mz_zip_writer_add_mem(&zip, "mimetype", mimetype.constData(),
                                  mimetype.size(), MZ_NO_COMPRESSION));
    QVERIFY(mz_zip_writer_add_mem(&zip, "textures/a/graph.json",
                                  graph.constData(), graph.size(),
                                  MZ_DEFAULT_COMPRESSION));
    void* buf = nullptr;
    size_t size = 0;
    QVERIFY(mz_zip_writer_finalize_heap_archive(&zip, &buf, &size));
    const QByteArray bytes(static_cast<const char*>(buf), int(size));
    mz_zip_writer_end(&zip);
    mz_free(buf);

    mz_zip_archive reader = {};
    QVERIFY(mz_zip_reader_init_mem(&reader, bytes.constData(), bytes.size(), 0));
    QCOMPARE(int(mz_zip_reader_get_num_files(&reader)), 2);
    // The mimetype entry is first and stored, as packages require.
    mz_zip_archive_file_stat stat;
    QVERIFY(mz_zip_reader_file_stat(&reader, 0, &stat));
    QCOMPARE(QByteArray(stat.m_filename), QByteArray("mimetype"));
    QCOMPARE(int(stat.m_method), 0);
    size_t outSize = 0;
    void* out = mz_zip_reader_extract_file_to_heap(&reader, "textures/a/graph.json",
                                                   &outSize, 0);
    QVERIFY(out);
    QCOMPARE(QByteArray(static_cast<const char*>(out), int(outSize)), graph);
    mz_free(out);
    mz_zip_reader_end(&reader);
}

namespace {
struct Quad {
    // Two triangles in the XY plane, UVs matching XY: tangent must be +X.
    float pos[4][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    int index[6] = {0, 1, 2, 0, 2, 3};
    float tangent[6][4] = {};
};
} // namespace

void TestDependencies::mikktspaceQuad()
{
    Quad quad;
    SMikkTSpaceInterface iface = {};
    iface.m_getNumFaces = [](const SMikkTSpaceContext*) { return 2; };
    iface.m_getNumVerticesOfFace = [](const SMikkTSpaceContext*, int) { return 3; };
    iface.m_getPosition = [](const SMikkTSpaceContext* c, float out[], int f, int v) {
        auto* q = static_cast<Quad*>(c->m_pUserData);
        std::copy(q->pos[q->index[f * 3 + v]], q->pos[q->index[f * 3 + v]] + 3, out);
    };
    iface.m_getNormal = [](const SMikkTSpaceContext*, float out[], int, int) {
        out[0] = 0; out[1] = 0; out[2] = 1;
    };
    iface.m_getTexCoord = [](const SMikkTSpaceContext* c, float out[], int f, int v) {
        auto* q = static_cast<Quad*>(c->m_pUserData);
        std::copy(q->uv[q->index[f * 3 + v]], q->uv[q->index[f * 3 + v]] + 2, out);
    };
    iface.m_setTSpaceBasic = [](const SMikkTSpaceContext* c, const float t[], float sign,
                                int f, int v) {
        auto* q = static_cast<Quad*>(c->m_pUserData);
        auto* out = q->tangent[f * 3 + v];
        out[0] = t[0]; out[1] = t[1]; out[2] = t[2]; out[3] = sign;
    };
    SMikkTSpaceContext ctx = {&iface, &quad};
    QVERIFY(genTangSpaceDefault(&ctx));
    for (auto& t : quad.tangent) {
        QVERIFY(std::abs(t[0] - 1.0f) < 1e-4f);
        QVERIFY(std::abs(t[1]) < 1e-4f);
        QVERIFY(std::abs(t[2]) < 1e-4f);
        QCOMPARE(t[3], 1.0f);
    }
}

void TestDependencies::glslangAcceptsValidEs300()
{
    auto r = glsl::validateFragmentEs300(R"(#version 300 es
precision highp float;
precision highp int;
uniform sampler2D image;
uniform float prop_strength;
in vec2 v_texCoord;
out vec4 fragColor;
void main() {
    vec4 c = texture(image, v_texCoord);
    for (int i = 0; i < 4; i++) c.rgb *= prop_strength;
    fragColor = c;
}
)");
    QVERIFY2(r.ok, qPrintable(r.log));
    QVERIFY(r.diagnostics.isEmpty());
}

void TestDependencies::glslangReportsErrorsWithLines()
{
    auto r = glsl::validateFragmentEs300(
        "#version 300 es\n"
        "precision highp float;\n"
        "out vec4 fragColor;\n"
        "void main() {\n"
        "    fragColor = vec4(undeclaredThing);\n"
        "}\n");
    QVERIFY(!r.ok);
    QVERIFY(!r.diagnostics.isEmpty());
    QCOMPARE(r.diagnostics[0].severity, glsl::Diagnostic::Error);
    QCOMPARE(r.diagnostics[0].line, 5);
    QVERIFY(r.diagnostics[0].message.contains("undeclaredThing"));
}

void TestDependencies::glslangEnforcesDrawBufferLimit()
{
    // Four outputs: the WebGL2 maximum.
    auto four = glsl::validateFragmentEs300(R"(#version 300 es
precision highp float;
layout(location = 0) out vec4 o0;
layout(location = 1) out vec4 o1;
layout(location = 2) out vec4 o2;
layout(location = 3) out vec4 o3;
void main() { o0 = o1 = o2 = o3 = vec4(1.0); }
)");
    QVERIFY2(four.ok, qPrintable(four.log));

    // A fifth is beyond MAX_DRAW_BUFFERS on WebGL2, whatever the desktop GPU allows.
    auto five = glsl::validateFragmentEs300(R"(#version 300 es
precision highp float;
layout(location = 0) out vec4 o0;
layout(location = 4) out vec4 o4;
void main() { o0 = o4 = vec4(1.0); }
)");
    QVERIFY(!five.ok);
}

void TestDependencies::glslangRejectsDesktopOnlyGlsl()
{
    // Valid GLSL 1.50 (what the desktop driver accepts), not GLSL ES 3.00:
    // double precision doesn't exist on WebGL2.
    auto r = glsl::validateFragmentEs300(R"(#version 300 es
precision highp float;
out vec4 fragColor;
void main() { double d = 1.0; fragColor = vec4(float(d)); }
)");
    QVERIFY(!r.ok);
}

QTEST_MAIN(TestDependencies)
#include "tst_dependencies.moc"
