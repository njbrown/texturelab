#include "../meshdata.h"
#include "../renderer/renderer.h"
#include "geometry.h"

#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLVertexArrayObject>

#define BUFFER_OFFSET(i) ((char*)NULL + (i))

Mesh* createMeshFromData(QOpenGLFunctions* gl, const MeshData& data)
{
    if (data.isEmpty())
        return nullptr;
    // The layout the generated meshes use: position, normal, uv, tangent.
    constexpr int kFloats = 12;
    constexpr int kStride = kFloats * sizeof(float);
    const int count = data.vertexCount();
    std::vector<float> interleaved;
    interleaved.reserve(size_t(count) * kFloats);
    for (int i = 0; i < count; ++i) {
        interleaved.insert(interleaved.end(), data.positions.begin() + i * 3,
                           data.positions.begin() + i * 3 + 3);
        interleaved.insert(interleaved.end(), data.normals.begin() + i * 3,
                           data.normals.begin() + i * 3 + 3);
        interleaved.insert(interleaved.end(), data.uvs.begin() + i * 2, data.uvs.begin() + i * 2 + 2);
        interleaved.insert(interleaved.end(), data.tangents.begin() + i * 4,
                           data.tangents.begin() + i * 4 + 4);
    }

    auto* vao = new QOpenGLVertexArrayObject();
    vao->create();
    vao->bind();
    auto* vbo = new QOpenGLBuffer(QOpenGLBuffer::VertexBuffer);
    vbo->create();
    vbo->bind();
    vbo->setUsagePattern(QOpenGLBuffer::StaticDraw);
    vbo->allocate(interleaved.data(), int(interleaved.size() * sizeof(float)));
    const struct {
        VertexUsage usage;
        int size, offset;
    } attribs[] = {{VertexUsage::Position, 3, 0},
                   {VertexUsage::Normal, 3, 3},
                   {VertexUsage::TexCoord0, 2, 6},
                   {VertexUsage::Tangent, 4, 8}};
    for (const auto& a : attribs) {
        gl->glEnableVertexAttribArray(int(a.usage));
        gl->glVertexAttribPointer(int(a.usage), a.size, GL_FLOAT, GL_FALSE, kStride,
                                  BUFFER_OFFSET(a.offset * sizeof(float)));
    }
    vao->release();

    auto* ibo = new QOpenGLBuffer(QOpenGLBuffer::IndexBuffer);
    ibo->create();
    ibo->bind();
    ibo->setUsagePattern(QOpenGLBuffer::StaticDraw);
    ibo->allocate(data.indices.data(), int(data.indices.size() * sizeof(unsigned int)));

    auto* mesh = new Mesh();
    mesh->vao = vao;
    mesh->vbos[0] = vbo;
    mesh->meshType = MeshType::Generated;
    mesh->indexBuffer = ibo;
    mesh->numElements = int(data.indices.size());
    mesh->indexByteOffset = 0;
    mesh->indexType = GL_UNSIGNED_INT;
    mesh->primitiveMode = GL_TRIANGLES;
    mesh->attribs = {VertexUsage::Position, VertexUsage::Normal, VertexUsage::TexCoord0,
                     VertexUsage::Tangent};
    return mesh;
}
