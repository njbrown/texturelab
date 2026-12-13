#include "meshdata.h"

#include <QMatrix4x4>
#include <QQuaternion>
#include <QtEndian>
#include <cmath>
#include <cstring>
#include <functional>

#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_INCLUDE_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#include "gltf/tiny_gltf.h"

extern "C" {
#include "mikktspace.h"
}

void MeshData::normalize(float target)
{
    const QVector3D c = center();
    const float r = radius();
    const float s = r > 1e-12f ? target / r : 1.0f;
    for (size_t i = 0; i + 2 < positions.size(); i += 3) {
        positions[i] = (positions[i] - c.x()) * s;
        positions[i + 1] = (positions[i + 1] - c.y()) * s;
        positions[i + 2] = (positions[i + 2] - c.z()) * s;
    }
    boundsMin = (boundsMin - c) * s;
    boundsMax = (boundsMax - c) * s;
}

namespace meshdata {

bool looksLikeGlb(const QByteArray& bytes)
{
    if (bytes.size() < 20 || !bytes.startsWith("glTF"))
        return false;
    const auto* p = reinterpret_cast<const uchar*>(bytes.constData());
    const quint32 version = qFromLittleEndian<quint32>(p + 4);
    const quint32 length = qFromLittleEndian<quint32>(p + 8);
    return version == 2 && length <= quint32(bytes.size()) && length >= 20;
}

namespace {

// Images are the file's own textures: not used, so not decoded.
bool skipImage(tinygltf::Image*, const int, std::string*, std::string*, int, int,
               const unsigned char*, int, void*)
{
    return true;
}

// Reads accessor `index` as floats, `components` per element.
bool readFloats(const tinygltf::Model& model, int index, int components, std::vector<float>* out)
{
    if (index < 0 || index >= int(model.accessors.size()))
        return false;
    const auto& acc = model.accessors[index];
    if (acc.bufferView < 0 || acc.bufferView >= int(model.bufferViews.size()) || acc.sparse.isSparse)
        return false;
    const auto& view = model.bufferViews[acc.bufferView];
    if (view.buffer < 0 || view.buffer >= int(model.buffers.size()))
        return false;
    const auto& buffer = model.buffers[view.buffer].data;
    const int have = acc.type == TINYGLTF_TYPE_SCALAR ? 1 : acc.type;
    if (have < components)
        return false;
    int compSize = 0;
    switch (acc.componentType) {
    case TINYGLTF_COMPONENT_TYPE_FLOAT: compSize = 4; break;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
    case TINYGLTF_COMPONENT_TYPE_SHORT: compSize = 2; break;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
    case TINYGLTF_COMPONENT_TYPE_BYTE: compSize = 1; break;
    default: return false;
    }
    const size_t stride = view.byteStride ? view.byteStride : size_t(compSize * have);
    const size_t start = view.byteOffset + acc.byteOffset;
    if (acc.count == 0)
        return true;
    const size_t last = start + stride * (acc.count - 1) + size_t(compSize * have);
    if (last > buffer.size() || last > view.byteOffset + view.byteLength)
        return false;
    out->reserve(out->size() + acc.count * components);
    for (size_t i = 0; i < acc.count; ++i) {
        const unsigned char* e = buffer.data() + start + i * stride;
        for (int c = 0; c < components; ++c) {
            const unsigned char* v = e + c * compSize;
            float f = 0;
            switch (acc.componentType) {
            case TINYGLTF_COMPONENT_TYPE_FLOAT: std::memcpy(&f, v, 4); break;
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT: {
                quint16 u; std::memcpy(&u, v, 2);
                f = acc.normalized ? u / 65535.0f : float(u);
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_SHORT: {
                qint16 s; std::memcpy(&s, v, 2);
                f = acc.normalized ? std::max(s / 32767.0f, -1.0f) : float(s);
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
                f = acc.normalized ? *v / 255.0f : float(*v);
                break;
            case TINYGLTF_COMPONENT_TYPE_BYTE: {
                const auto s = static_cast<signed char>(*v);
                f = acc.normalized ? std::max(s / 127.0f, -1.0f) : float(s);
                break;
            }
            }
            if (!std::isfinite(f))
                return false;
            out->push_back(f);
        }
    }
    return true;
}

bool readIndices(const tinygltf::Model& model, int index, std::vector<unsigned int>* out)
{
    const auto& acc = model.accessors[index];
    if (acc.bufferView < 0 || acc.bufferView >= int(model.bufferViews.size()) || acc.sparse.isSparse ||
        acc.type != TINYGLTF_TYPE_SCALAR)
        return false;
    const auto& view = model.bufferViews[acc.bufferView];
    if (view.buffer < 0 || view.buffer >= int(model.buffers.size()))
        return false;
    const auto& buffer = model.buffers[view.buffer].data;
    int size = 0;
    switch (acc.componentType) {
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT: size = 4; break;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT: size = 2; break;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE: size = 1; break;
    default: return false;
    }
    const size_t stride = view.byteStride ? view.byteStride : size_t(size);
    const size_t start = view.byteOffset + acc.byteOffset;
    if (acc.count && start + stride * (acc.count - 1) + size > std::min(buffer.size(), view.byteOffset + view.byteLength))
        return false;
    out->reserve(acc.count);
    for (size_t i = 0; i < acc.count; ++i) {
        const unsigned char* v = buffer.data() + start + i * stride;
        unsigned int x = 0;
        if (size == 4) std::memcpy(&x, v, 4);
        else if (size == 2) { quint16 s; std::memcpy(&s, v, 2); x = s; }
        else x = *v;
        out->push_back(x);
    }
    return true;
}

QMatrix4x4 localMatrix(const tinygltf::Node& node)
{
    QMatrix4x4 m;
    if (node.matrix.size() == 16) {
        // Column-major in glTF.
        float v[16];
        for (int i = 0; i < 16; ++i)
            v[i] = float(node.matrix[i]);
        return QMatrix4x4(v).transposed();
    }
    if (node.translation.size() == 3)
        m.translate(float(node.translation[0]), float(node.translation[1]), float(node.translation[2]));
    if (node.rotation.size() == 4)
        m.rotate(QQuaternion(float(node.rotation[3]), float(node.rotation[0]), float(node.rotation[1]),
                             float(node.rotation[2])));
    if (node.scale.size() == 3)
        m.scale(float(node.scale[0]), float(node.scale[1]), float(node.scale[2]));
    return m;
}

// --- MikkTSpace --------------------------------------------------------------

int mkFaces(const SMikkTSpaceContext* c)
{
    return static_cast<MeshData*>(c->m_pUserData)->triangleCount();
}
int mkVertsOfFace(const SMikkTSpaceContext*, int) { return 3; }
void mkPosition(const SMikkTSpaceContext* c, float out[], int face, int vert)
{
    auto* m = static_cast<MeshData*>(c->m_pUserData);
    const unsigned i = m->indices[face * 3 + vert];
    std::memcpy(out, &m->positions[i * 3], 3 * sizeof(float));
}
void mkNormal(const SMikkTSpaceContext* c, float out[], int face, int vert)
{
    auto* m = static_cast<MeshData*>(c->m_pUserData);
    const unsigned i = m->indices[face * 3 + vert];
    std::memcpy(out, &m->normals[i * 3], 3 * sizeof(float));
}
void mkUv(const SMikkTSpaceContext* c, float out[], int face, int vert)
{
    auto* m = static_cast<MeshData*>(c->m_pUserData);
    const unsigned i = m->indices[face * 3 + vert];
    std::memcpy(out, &m->uvs[i * 2], 2 * sizeof(float));
}
void mkSetTangent(const SMikkTSpaceContext* c, const float t[], float sign, int face, int vert)
{
    auto* m = static_cast<MeshData*>(c->m_pUserData);
    const unsigned i = m->indices[face * 3 + vert];
    // Shared vertices get the last face's tangent: mikktspace gives the
    // same one for a vertex whose faces agree, which welded meshes do.
    m->tangents[i * 4 + 0] = t[0];
    m->tangents[i * 4 + 1] = t[1];
    m->tangents[i * 4 + 2] = t[2];
    m->tangents[i * 4 + 3] = sign;
}

void computeNormals(MeshData* m)
{
    m->normals.assign(m->positions.size(), 0.0f);
    for (size_t f = 0; f + 2 < m->indices.size(); f += 3) {
        const unsigned a = m->indices[f], b = m->indices[f + 1], c = m->indices[f + 2];
        const QVector3D pa(m->positions[a * 3], m->positions[a * 3 + 1], m->positions[a * 3 + 2]);
        const QVector3D pb(m->positions[b * 3], m->positions[b * 3 + 1], m->positions[b * 3 + 2]);
        const QVector3D pc(m->positions[c * 3], m->positions[c * 3 + 1], m->positions[c * 3 + 2]);
        const QVector3D n = QVector3D::crossProduct(pb - pa, pc - pa); // area weighted
        for (unsigned v : {a, b, c})
            for (int k = 0; k < 3; ++k)
                m->normals[v * 3 + k] += n[k];
    }
    for (size_t i = 0; i + 2 < m->normals.size(); i += 3) {
        QVector3D n(m->normals[i], m->normals[i + 1], m->normals[i + 2]);
        n = n.lengthSquared() > 0 ? n.normalized() : QVector3D(0, 1, 0);
        m->normals[i] = n.x();
        m->normals[i + 1] = n.y();
        m->normals[i + 2] = n.z();
    }
}

} // namespace

void generateTangents(MeshData* mesh)
{
    mesh->tangents.assign(size_t(mesh->vertexCount()) * 4, 0.0f);
    for (size_t i = 3; i < mesh->tangents.size(); i += 4)
        mesh->tangents[i] = 1.0f;
    SMikkTSpaceInterface iface = {};
    iface.m_getNumFaces = mkFaces;
    iface.m_getNumVerticesOfFace = mkVertsOfFace;
    iface.m_getPosition = mkPosition;
    iface.m_getNormal = mkNormal;
    iface.m_getTexCoord = mkUv;
    iface.m_setTSpaceBasic = mkSetTangent;
    SMikkTSpaceContext ctx = {};
    ctx.m_pInterface = &iface;
    ctx.m_pUserData = mesh;
    genTangSpaceDefault(&ctx);
}

bool loadGlb(const QByteArray& bytes, MeshData* out, QString* error)
{
    auto fail = [&](const QString& why) {
        if (error)
            *error = why;
        return false;
    };
    if (!looksLikeGlb(bytes))
        return fail(QStringLiteral("not a binary glTF (.glb) file"));

    tinygltf::TinyGLTF loader;
    loader.SetImageLoader(skipImage, nullptr);
    tinygltf::Model model;
    std::string err, warn;
    if (!loader.LoadBinaryFromMemory(&model, &err, &warn,
                                     reinterpret_cast<const unsigned char*>(bytes.constData()),
                                     unsigned(bytes.size())))
        return fail(QString::fromStdString(err.empty() ? "can't be read" : err).trimmed());

    MeshData m;
    bool anyTangents = true;
    QString problem;

    std::function<void(int, const QMatrix4x4&, int)> visit = [&](int nodeIndex,
                                                                 const QMatrix4x4& parent,
                                                                 int depth) {
        if (!problem.isEmpty() || nodeIndex < 0 || nodeIndex >= int(model.nodes.size()) || depth > 64)
            return;
        const auto& node = model.nodes[nodeIndex];
        const QMatrix4x4 world = parent * localMatrix(node);
        const QMatrix3x3 normalMatrix = world.normalMatrix();
        if (node.mesh >= 0 && node.mesh < int(model.meshes.size())) {
            for (const auto& prim : model.meshes[node.mesh].primitives) {
                if (prim.mode != TINYGLTF_MODE_TRIANGLES && prim.mode != -1)
                    continue; // points, lines and strips aren't surfaces to texture
                const auto pos = prim.attributes.find("POSITION");
                if (pos == prim.attributes.end())
                    continue;
                std::vector<float> p, n, uv, t;
                if (!readFloats(model, pos->second, 3, &p)) {
                    problem = QStringLiteral("a mesh's positions can't be read");
                    return;
                }
                const size_t count = p.size() / 3;
                if (m.vertexCount() + count > size_t(kMaxVertices)) {
                    problem = QStringLiteral("more than %1 vertices").arg(kMaxVertices);
                    return;
                }
                if (auto it = prim.attributes.find("NORMAL"); it != prim.attributes.end())
                    if (!readFloats(model, it->second, 3, &n) || n.size() != count * 3)
                        n.clear();
                if (auto it = prim.attributes.find("TEXCOORD_0"); it != prim.attributes.end())
                    if (!readFloats(model, it->second, 2, &uv) || uv.size() != count * 2)
                        uv.clear();
                if (auto it = prim.attributes.find("TANGENT"); it != prim.attributes.end())
                    if (!readFloats(model, it->second, 4, &t) || t.size() != count * 4)
                        t.clear();
                std::vector<unsigned int> idx;
                if (prim.indices >= 0) {
                    if (prim.indices >= int(model.accessors.size()) || !readIndices(model, prim.indices, &idx)) {
                        problem = QStringLiteral("a mesh's indices can't be read");
                        return;
                    }
                }
                else {
                    for (size_t i = 0; i < count; ++i)
                        idx.push_back(unsigned(i));
                }
                idx.resize(idx.size() - idx.size() % 3);
                for (unsigned i : idx)
                    if (i >= count) {
                        problem = QStringLiteral("a mesh's indices are out of range");
                        return;
                    }
                if (m.triangleCount() + idx.size() / 3 > size_t(kMaxTriangles)) {
                    problem = QStringLiteral("more than %1 triangles").arg(kMaxTriangles);
                    return;
                }
                // A primitive without normals gets them computed on the merged
                // mesh; one without tangents makes the whole mesh use MikkTSpace.
                anyTangents &= !t.empty() && !n.empty() && !uv.empty();
                const unsigned base = unsigned(m.vertexCount());
                const bool flip = world.determinant() < 0; // mirrored: keep the winding
                for (size_t f = 0; f < idx.size(); f += 3) {
                    m.indices.push_back(base + idx[f]);
                    m.indices.push_back(base + idx[flip ? f + 2 : f + 1]);
                    m.indices.push_back(base + idx[flip ? f + 1 : f + 2]);
                }
                for (size_t i = 0; i < count; ++i) {
                    const QVector3D wp = world.map(QVector3D(p[i * 3], p[i * 3 + 1], p[i * 3 + 2]));
                    m.positions.insert(m.positions.end(), {wp.x(), wp.y(), wp.z()});
                    // No normals: NaN, computed once the mesh is merged.
                    QVector3D wn(std::nanf(""), std::nanf(""), std::nanf(""));
                    if (!n.empty()) {
                        const float* nm = normalMatrix.constData();
                        const QVector3D ln(n[i * 3], n[i * 3 + 1], n[i * 3 + 2]);
                        // QMatrix3x3 is column-major.
                        wn = QVector3D(nm[0] * ln.x() + nm[3] * ln.y() + nm[6] * ln.z(),
                                       nm[1] * ln.x() + nm[4] * ln.y() + nm[7] * ln.z(),
                                       nm[2] * ln.x() + nm[5] * ln.y() + nm[8] * ln.z())
                                 .normalized();
                    }
                    m.normals.insert(m.normals.end(), {wn.x(), wn.y(), wn.z()});
                    m.uvs.push_back(uv.empty() ? 0.0f : uv[i * 2]);
                    m.uvs.push_back(uv.empty() ? 0.0f : uv[i * 2 + 1]);
                    QVector3D wt;
                    float w = 1.0f;
                    if (!t.empty()) {
                        wt = world.mapVector(QVector3D(t[i * 4], t[i * 4 + 1], t[i * 4 + 2])).normalized();
                        w = t[i * 4 + 3] < 0 ? -1.0f : 1.0f;
                        if (flip)
                            w = -w;
                    }
                    m.tangents.insert(m.tangents.end(), {wt.x(), wt.y(), wt.z(), w});
                }
            }
        }
        for (int child : node.children)
            visit(child, world, depth + 1);
    };

    std::vector<int> roots;
    const int sceneIndex = model.defaultScene >= 0 ? model.defaultScene : 0;
    if (sceneIndex < int(model.scenes.size()))
        roots = model.scenes[sceneIndex].nodes;
    else
        for (int i = 0; i < int(model.nodes.size()); ++i)
            roots.push_back(i); // no scene: every node, flattened
    for (int r : roots)
        visit(r, QMatrix4x4(), 0);
    if (!problem.isEmpty())
        return fail(problem);
    if (m.isEmpty())
        return fail(QStringLiteral("it holds no triangles"));

    // Normals: a primitive without them was padded with NaN.
    bool missingNormals = false;
    for (float v : m.normals)
        if (std::isnan(v)) {
            missingNormals = true;
            break;
        }
    if (missingNormals)
        computeNormals(&m); // all of them, smooth: simplest consistent answer
    if (!anyTangents || missingNormals)
        generateTangents(&m);

    m.boundsMin = m.boundsMax = QVector3D(m.positions[0], m.positions[1], m.positions[2]);
    for (size_t i = 0; i + 2 < m.positions.size(); i += 3)
        for (int k = 0; k < 3; ++k) {
            m.boundsMin[k] = std::min(m.boundsMin[k], m.positions[i + k]);
            m.boundsMax[k] = std::max(m.boundsMax[k], m.positions[i + k]);
        }
    *out = std::move(m);
    return true;
}

} // namespace meshdata
