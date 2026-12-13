#pragma once

// Mesh geometry on the CPU, and the GLB loader (spec §C4 "Mesh loading",
// §A10 phase 5). GL-free, so models can be validated and counted where no
// context exists (the Project panel, the package reader, tests).

#include <QByteArray>
#include <QString>
#include <QVector3D>
#include <vector>

struct MeshData {
    // Per vertex: position 3, normal 3, uv 2, tangent 4 (xyz, w = handedness).
    std::vector<float> positions;
    std::vector<float> normals;
    std::vector<float> uvs;
    std::vector<float> tangents;
    std::vector<unsigned int> indices; // triangles

    QVector3D boundsMin;
    QVector3D boundsMax;

    int vertexCount() const { return int(positions.size() / 3); }
    int triangleCount() const { return int(indices.size() / 3); }
    bool isEmpty() const { return indices.empty(); }
    QVector3D center() const { return (boundsMin + boundsMax) * 0.5f; }
    float radius() const { return (boundsMax - boundsMin).length() * 0.5f; }

    // Scaled about the bounds' centre to fit a sphere of `radius`, then
    // moved so the centre is at the origin: models of any unit sit where
    // the built-in meshes do.
    void normalize(float radius = 2.0f);
};

namespace meshdata {

// Hard limits for a model a file can embed.
constexpr int kMaxVertices = 4'000'000;
constexpr int kMaxTriangles = 4'000'000;

// "glTF" magic and version 2, with a consistent length: what a reader checks
// before trusting the bytes as `model/gltf-binary` (spec §A3).
bool looksLikeGlb(const QByteArray& bytes);

// Every triangle primitive of every mesh in the default scene, with node
// transforms applied, merged into one mesh (spec §C4). Missing normals are
// computed (smooth), missing UVs are zero and missing tangents come from
// MikkTSpace. Images and materials in the file are ignored: the texture on
// the object comes from the project. False with `error` when it can't be
// read or holds no triangles.
bool loadGlb(const QByteArray& bytes, MeshData* mesh, QString* error = nullptr);

// MikkTSpace tangents for `mesh` (positions, normals and uvs set).
void generateTangents(MeshData* mesh);

} // namespace meshdata
