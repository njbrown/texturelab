#include "shaderpreview.h"

#include "libraries/library.h"
#include "project.h"
#include "props.h"
#include "textureinstancenode.h"
#include "shadertexture.h"

namespace shaderpreview {

Preview build(const TextureProjectPtr& shader, Library* library, int resolution)
{
    Preview p;
    if (!shader || !shader->isShader() || !shader->shader || !library)
        return p;
    p.graph = TextureProject::createEmpty(library);
    p.graph->name = shader->name + QStringLiteral(" (preview)");
    p.graph->textureWidth = p.graph->textureHeight = resolution;

    auto* instance = new TextureInstanceNode();
    instance->id = QStringLiteral("preview_") + shader->textureId;
    instance->refTextureId = shader->textureId;
    p.node = TextureNodePtr(instance);
    p.graph->addNode(p.node);

    const auto& def = shader->shader->definition;
    int n = 0;
    for (const auto& in : def.inputs) {
        const PreviewSource source = def.previewSource(in.id);
        TextureNodePtr feed;
        if (source.kind == PreviewSource::Color) {
            feed = library->createNode(QStringLiteral("color"));
            if (feed)
                feed->setProp(QStringLiteral("color"), source.color);
        }
        else if (source.kind == PreviewSource::Image && !source.image.isEmpty()) {
            feed = library->createNode(QStringLiteral("image"));
            if (feed && feed->props.contains(QStringLiteral("image")))
                feed->props[QStringLiteral("image")]->setValue(source.image);
        }
        if (!feed)
            continue;
        feed->id = QStringLiteral("preview_in_%1").arg(n++);
        p.graph->addNode(feed);
        p.graph->addConnection(feed, p.node, in.id);
    }
    Project::bindShaderInstances(p.graph, [shader](const QString& id) {
        return id == shader->textureId ? shader : TextureProjectPtr();
    });
    return p;
}

} // namespace shaderpreview
