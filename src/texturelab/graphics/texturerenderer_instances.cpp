// Graph textures used as nodes (spec §A6.2): expansion, transient inner
// textures and memoisation. Part of TextureRenderer.

#include "texturerenderer.h"

#include "../document.h"
#include "../graphinputnode.h"
#include "../libraries/library.h"
#include "../props.h"
#include "../textureinstancenode.h"
#include "noderenderer.h"
#include "renderutil.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions_3_2_Core>
#include <QOpenGLShaderProgram>

#include <functional>

namespace {

bool isGraphInput(const TextureNodePtr& node)
{
    return node && node->typeName == QLatin1String(GraphInputNode::kTypeName);
}

bool isOutput(const TextureNodePtr& node)
{
    return node && node->typeName == QLatin1String("output");
}

// A copy of `texture` to render an instance from: its nodes (same ids,
// props, seeds), connections and variables. The library is shared, so
// copying costs no library and no file round trip.
TextureProjectPtr copyTexture(const TextureProjectPtr& texture)
{
    TextureProjectPtr copy(new TextureProject());
    copy->name = texture->name;
    copy->library = texture->library;
    copy->libraryVersion = texture->libraryVersion;
    copy->textureId = texture->textureId;
    copy->document = texture->document;
    copy->textureWidth = texture->textureWidth;
    copy->textureHeight = texture->textureHeight;
    if (!texture->library)
        return copy;
    for (const auto& node : texture->nodes) {
        if (!node)
            continue;
        auto n = texture->library->createNode(node->typeName);
        if (!n)
            continue;
        n->id = node->id;
        n->randomSeed = node->randomSeed;
        n->exportName = node->exportName;
        n->pos = node->pos;
        for (auto* prop : node->props)
            if (auto* target = n->props.value(prop->name))
                target->fromJsonValue(prop->toJsonValue());
        if (node->typeName.startsWith(QLatin1Char('@'))) {
            QJsonObject def;
            node->writeJson(def);
            n->readJson(def);
        }
        copy->nodes.insert(n->id, n);
    }
    for (const auto& con : texture->connections) {
        if (!con || !con->leftNode || !con->rightNode)
            continue;
        auto left = copy->nodes.value(con->leftNode->id);
        auto right = copy->nodes.value(con->rightNode->id);
        if (left && right)
            copy->addConnection(left, con->leftNodeOutputName, right, con->rightNodeInputName);
    }
    for (const auto& var : texture->variables)
        if (var)
            copy->variables.append(var->clone());
    // Nested @texture nodes use the document's textures, as in the original.
    if (copy->document)
        for (const auto& node : std::as_const(copy->nodes))
            if (node->isTextureInstance())
                copy->document->bindInstance(copy, node);
    return copy;
}

} // namespace

TextureProjectPtr TextureRenderer::usedGraph(const TextureNodePtr& node) const
{
    if (!node || !node->isTextureInstance())
        return {};
    auto* instance = static_cast<TextureInstanceNode*>(node.data());
    if (!instance->refersToGraph())
        return {};
    auto texture = instance->boundTexture.toStrongRef();
    return texture && !texture->isShader() ? texture : TextureProjectPtr();
}

QByteArray TextureRenderer::textureSignature(const TextureProjectPtr& texture, int depth) const
{
    if (!texture || texture->isShader() || depth > TextureDocument::kMaxNestingDepth)
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(texture->libraryVersion.toUtf8());
    // Node revisions come from one global counter, so any edit to a node
    // (props, seed, a shader it uses recompiling) shows here.
    for (const auto& node : texture->nodes) {
        if (!node)
            continue;
        hash.addData(node->id.toUtf8());
        hash.addData(QByteArray::number(node->revision));
        if (auto used = usedGraph(node))
            hash.addData(textureSignature(used, depth + 1));
    }
    for (const auto& con : texture->connections) {
        if (!con || !con->leftNode || !con->rightNode)
            continue;
        hash.addData(QStringLiteral("%1.%2>%3.%4")
                         .arg(con->leftNode->id, con->leftNodeOutputName, con->rightNode->id,
                              con->rightNodeInputName)
                         .toUtf8());
    }
    return hash.result();
}

int TextureRenderer::expandedCount(const TextureNodePtr& node, int depth) const
{
    auto texture = usedGraph(node);
    if (!texture)
        return 1;
    if (depth > TextureDocument::kMaxNestingDepth)
        return kMaxExpandedNodes + 1;
    qint64 count = 0;
    for (const auto& inner : texture->nodes) {
        if (!inner)
            continue;
        count += usedGraph(inner) ? expandedCount(inner, depth + 1) : 1;
        if (count > kMaxExpandedNodes)
            return kMaxExpandedNodes + 1;
    }
    return int(count);
}

bool TextureRenderer::syncExpansion(InstanceExpansion& exp, const TextureNodePtr& node,
                                    const TextureProjectPtr& owner)
{
    auto texture = usedGraph(node);
    if (!texture)
        return false;
    const QByteArray signature = textureSignature(texture);
    if (!exp.copy || exp.signature != signature) {
        releaseExpansion(exp);
        exp.copy = copyTexture(texture);
        exp.signature = signature;
        exp.appliedValues = QJsonObject();
    }
    // The node's values (its overrides, else the texture's defaults) into
    // the copy's exposed variables, and from there into the linked props.
    QJsonObject values;
    for (auto* prop : node->props)
        values.insert(prop->name, prop->toJsonValue());
    if (values != exp.appliedValues) {
        for (auto* prop : node->props) {
            auto var = exp.copy->getVariableById(prop->name);
            if (!var || !var->prop || var->prop->type != prop->type)
                continue;
            var->prop->fromJsonValue(prop->toJsonValue());
            var->clampValue();
            exp.copy->applyVariable(var);
        }
        exp.appliedValues = values;
    }
    // Effective seed of an inner node: host + offset + its own (spec §A6.2).
    exp.copy->randomSeed = owner->randomSeed + int(node->randomSeed);
    return true;
}

void TextureRenderer::releaseExpansion(InstanceExpansion& exp)
{
    for (auto& holder : exp.programs)
        releaseProgram(holder);
    exp.programs.clear();
    for (auto& nested : exp.nested)
        if (nested)
            releaseExpansion(*nested);
    exp.nested.clear();
    exp.copy.reset();
    exp.signature.clear();
    exp.appliedValues = QJsonObject();
}

QHash<QString, TextureRenderer::FlatSource>
TextureRenderer::flatten(Flattening& flat, InstanceExpansion& exp,
                         const QHash<QString, FlatSource>& inputs, int depth)
{
    QHash<QString, FlatSource> results;
    const TextureProjectPtr copy = exp.copy;
    if (!copy)
        return results;

    QHash<QString, QList<ConnectionPtr>> into;
    for (const auto& con : copy->connections)
        if (con && con->leftNode && con->rightNode)
            into[con->rightNode->id].append(con);

    // What the outputs need, in dependency order (inputs first).
    QList<TextureNodePtr> order;
    QHash<QString, int> state; // 1 visiting, 2 done
    std::function<void(const TextureNodePtr&)> visit = [&](const TextureNodePtr& node) {
        int& s = state[node->id];
        if (s)
            return; // done, or a cycle (which can't render anyway)
        s = 1;
        // An aliased graph input reads nothing inside the texture.
        if (!(isGraphInput(node) && inputs.contains(node->id)))
            for (const auto& con : into.value(node->id)) {
                // A graph input's "preview" is test content for the texture
                // on its own; where it's used, it's never rendered.
                if (isGraphInput(node))
                    continue;
                visit(con->leftNode);
            }
        s = 2;
        order.append(node);
    };
    QList<TextureNodePtr> outputs;
    for (const auto& node : copy->nodes)
        if (isOutput(node))
            outputs.append(node);
    for (const auto& node : outputs)
        visit(node);

    // Where each node's ports end up.
    QHash<QString, QHash<QString, FlatSource>> ports;
    for (const auto& node : order) {
        if (flat.tooBig)
            return results;
        if (isGraphInput(node) && inputs.contains(node->id)) {
            ports[node->id].insert(QStringLiteral("output"), inputs.value(node->id));
            continue;
        }
        // What feeds each input of the node.
        QList<QPair<QString, FlatSource>> fed;
        if (!isGraphInput(node))
            for (const auto& con : into.value(node->id)) {
                if (node->isInputMissing(con->rightNodeInputName))
                    continue;
                const auto up = ports.value(con->leftNode->id);
                const FlatSource src = up.value(con->leftNode->resolveOutput(con->leftNodeOutputName));
                if (src.isValid())
                    fed.append({con->rightNodeInputName, src});
            }

        if (usedGraph(node)) {
            // A graph texture inside: flattened in place, its graph inputs
            // reading what feeds this node's ports.
            if (depth + 1 > TextureDocument::kMaxNestingDepth) {
                flat.tooBig = true;
                flat.error = QStringLiteral("Textures nest too deep.");
                return results;
            }
            auto& nested = exp.nested[node->id];
            if (!nested)
                nested = std::make_shared<InstanceExpansion>();
            if (!syncExpansion(*nested, node, copy))
                continue;
            QHash<QString, FlatSource> nestedInputs;
            for (const auto& [port, src] : fed)
                nestedInputs.insert(port, src);
            const auto out = flatten(flat, *nested, nestedInputs, depth + 1);
            for (auto it = out.begin(); it != out.end(); ++it)
                ports[node->id].insert(it.key(), it.value());
            continue;
        }

        if (int(flat.items.size()) >= flat.limit) {
            flat.tooBig = true;
            return results;
        }
        FlatItem item;
        item.node = node;
        item.owner = copy;
        item.expansion = &exp;
        item.inputs = fed;
        item.ports = portsOf(*node);
        const int index = int(flat.items.size());
        flat.items.append(item);
        for (const auto& port : item.ports)
            ports[node->id].insert(port, FlatSource{index, 0, port});
    }
    for (const auto& node : outputs) {
        const FlatSource src = ports.value(node->id).value(portsOf(*node).value(0));
        if (src.isValid())
            results.insert(node->id, src);
    }
    return results;
}

QByteArray TextureRenderer::memoKeyFor(const RenderGraph& graph, const TextureNodePtr& node,
                                       const TextureProjectPtr& owner) const
{
    QCryptographicHash hash(QCryptographicHash::Sha1);
    auto texture = usedGraph(node);
    hash.addData(texture ? texture->textureId.toUtf8() : QByteArray());
    hash.addData(textureSignature(texture));
    QJsonObject values;
    for (auto* prop : node->props)
        values.insert(prop->name, prop->toJsonValue());
    hash.addData(QJsonDocument(values).toJson(QJsonDocument::Compact));
    hash.addData(QByteArray::number(owner->randomSeed + node->randomSeed));
    hash.addData(QByteArray::number(owner->textureWidth) + 'x' +
                 QByteArray::number(owner->textureHeight));
    const auto inputs = currentInputs(graph, node);
    for (const auto& in : inputs) {
        if (node->isInputMissing(in.port))
            continue;
        // Upstream ids are per texture: inputs from the same node of the
        // same texture, rendered the same number of times, are the same.
        hash.addData(QStringLiteral("%1|%2|%3|%4|%5")
                         .arg(quintptr(owner.data()))
                         .arg(in.port, in.upstreamId, in.upstreamPort)
                         .arg(in.generation)
                         .toUtf8());
    }
    return hash.result();
}

QOpenGLShaderProgram* TextureRenderer::passThroughProgram()
{
    if (!copyProgram) {
        ContextScope scope(ctx, surface);
        copyProgram = buildProgram(
            RenderResourceCache::fragmentPreamble() + RenderResourceCache::randomLib() +
            RenderResourceCache::gradientLib() + RenderResourceCache::curveLib() +
            RenderResourceCache::generateInputDeclarations({QStringLiteral("image")}) +
            RenderResourceCache::generatePropDeclarations({}) +
            QStringLiteral("#line 0\nvec4 process(vec2 uv)\n{\n    return texture(image, uv);\n}\n"));
    }
    return copyProgram;
}

QOpenGLFramebufferObject* TextureRenderer::acquireTransient(int width, int height)
{
    for (int i = 0; i < transientFree.size(); ++i) {
        auto* fbo = transientFree[i];
        if (fbo->width() == width && fbo->height() == height) {
            transientFree.removeAt(i);
            transientUsed.append(fbo);
            return fbo;
        }
    }
    while (gl->glGetError() != GL_NO_ERROR) {
    }
    QOpenGLFramebufferObjectFormat format;
    format.setInternalTextureFormat(GL_RGBA32F);
    auto* fbo = new QOpenGLFramebufferObject(width, height, format);
    const GLenum err = gl->glGetError();
    if (!fbo->isValid() || err == GL_OUT_OF_MEMORY || shouldFailTextureAllocation(width)) {
        delete fbo;
        return nullptr;
    }
    gl->glBindTexture(GL_TEXTURE_2D, fbo->texture());
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    gl->glBindTexture(GL_TEXTURE_2D, 0);
    transientUsed.append(fbo);
    return fbo;
}

void TextureRenderer::releaseTransients()
{
    transientFree += transientUsed;
    transientUsed.clear();
}

bool TextureRenderer::instanceCommands(RenderNode& rn, const TextureNodePtr& node,
                                       const TextureProjectPtr& owner,
                                       QList<RenderCommand>& out,
                                       std::optional<ContextScope>& scope, bool* uploaded,
                                       QString* error)
{
    auto texture = usedGraph(node);
    if (!texture)
        return false;
    RenderGraph& graph = graphFor(owner);

    // Expansion bombs are refused before anything is built (spec §A6.2).
    if (expandedCount(node) > kMaxExpandedNodes) {
        *error = QStringLiteral("\"%1\" expands into more than %2 nodes, too many to render.")
                     .arg(texture->name)
                     .arg(kMaxExpandedNodes);
        return false;
    }

    const QByteArray key = memoKeyFor(graph, node, owner);
    rn.memoKey = key;

    // An identical instance has rendered (or is about to, earlier in this
    // batch): copy its outputs.
    auto hit = memo.constFind(key);
    if (hit != memo.constEnd()) {
        auto g = graphs.find(hit->first);
        const RenderNode* source = nullptr;
        if (g != graphs.end()) {
            auto s = g->nodes.constFind(hit->second);
            if (s != g->nodes.constEnd() && &*s != &rn && s->memoKey == key &&
                s->generation != 0 && s->ports == rn.ports && s->width == rn.width &&
                s->height == rn.height)
                source = &*s;
        }
        if (source) {
            QOpenGLShaderProgram* program = passThroughProgram();
            for (const auto& port : rn.ports) {
                RenderCommand cmd;
                cmd.nodeId = node->id;
                cmd.textureWidth = rn.width;
                cmd.textureHeight = rn.height;
                cmd.fboId = 0;
                cmd.textureId = rn.outputs.value(port)->texture();
                cmd.outputNames = {port};
                cmd.outputTextureIds = {cmd.textureId};
                cmd.shaderId = program->programId();
                cmd.shaderLinked = program->isLinked();
                cmd.randomSeed = 0;
                cmd.inputNames = {QStringLiteral("image")};
                cmd.inputs.append({QString(), QStringLiteral("image"),
                                   source->outputs.value(port)->texture()});
                out.append(cmd);
            }
            instanceMemoHits++;
            return true;
        }
    }

    if (!rn.expansion)
        rn.expansion = std::make_shared<InstanceExpansion>();
    if (!scope)
        scope.emplace(ctx, surface);
    if (!syncExpansion(*rn.expansion, node, owner))
        return false;

    // What feeds the instance's ports: the host's textures.
    QHash<QString, FlatSource> inputs;
    for (const auto& con : owner->connections) {
        if (con->rightNode != node || !con->leftNode || node->isInputMissing(con->rightNodeInputName))
            continue;
        auto up = graph.nodes.constFind(con->leftNode->id);
        if (up == graph.nodes.constEnd() || up->bound != con->leftNode.data() ||
            !up->outputs.value(con->leftNodeOutputName))
            continue;
        inputs.insert(con->rightNodeInputName,
                      FlatSource{-1, up->outputs.value(con->leftNodeOutputName)->texture(),
                                 QString()});
    }

    Flattening flat;
    flat.limit = kMaxExpandedNodes;
    const auto results = flatten(flat, *rn.expansion, inputs, 0);
    if (flat.tooBig) {
        *error = flat.error.isEmpty()
                     ? QStringLiteral("\"%1\" expands into more than %2 nodes, too many to render.")
                           .arg(texture->name)
                           .arg(kMaxExpandedNodes)
                     : flat.error;
        return false;
    }

    // The instance's outputs are where its output nodes render.
    for (const auto& port : rn.ports) {
        const FlatSource src = results.value(port);
        if (src.item >= 0)
            flat.items[src.item].fixedTargets.insert(src.port, rn.outputs.value(port)->texture());
    }

    // Each inner texture is reused once its last reader has rendered.
    QList<int> lastUse(flat.items.size());
    for (int i = 0; i < flat.items.size(); ++i)
        lastUse[i] = i;
    for (int j = 0; j < flat.items.size(); ++j)
        for (const auto& [port, src] : flat.items[j].inputs)
            if (src.item >= 0)
                lastUse[src.item] = qMax(lastUse[src.item], j);
    QList<QList<int>> freedAfter(flat.items.size());
    for (int i = 0; i < flat.items.size(); ++i)
        freedAfter[lastUse[i]].append(i);

    QList<QMap<QString, QOpenGLFramebufferObject*>> transients(flat.items.size());
    QList<QMap<QString, GLuint>> textures(flat.items.size());
    auto giveBack = [&](int i) {
        for (auto* fbo : std::as_const(transients[i])) {
            transientUsed.removeOne(fbo);
            transientFree.append(fbo);
        }
        transients[i].clear();
    };
    for (int i = 0; i < flat.items.size(); ++i) {
        FlatItem& item = flat.items[i];
        QList<GLuint> outputs;
        for (const auto& port : item.ports) {
            GLuint id = item.fixedTargets.value(port);
            if (!id) {
                auto* fbo = acquireTransient(rn.width, rn.height);
                if (!fbo) {
                    // Out of memory (spec §A6.2): free what's pooled, retry
                    // once, then report rather than lower the resolution.
                    for (auto* spare : std::as_const(transientFree))
                        retire(spare);
                    transientFree.clear();
                    fbo = acquireTransient(rn.width, rn.height);
                }
                if (!fbo) {
                    for (int k = 0; k <= i; ++k)
                        giveBack(k);
                    *error = QStringLiteral("Not enough GPU memory to render \"%1\" at %2×%3.")
                                 .arg(texture->name)
                                 .arg(rn.width)
                                 .arg(rn.height);
                    return false;
                }
                transients[i].insert(port, fbo);
                id = fbo->texture();
            }
            textures[i].insert(port, id);
            outputs.append(id);
        }
        QList<QPair<QString, GLuint>> fed;
        for (const auto& [port, src] : item.inputs)
            fed.append({port, src.item >= 0 ? textures[src.item].value(src.port) : src.external});

        QOpenGLShaderProgram* program = nullptr;
        if (item.node->isTextureInstance()) {
            program = instanceProgram(item.node);
        }
        else {
            RenderNode& holder = item.expansion->programs[item.node->id];
            if (!holder.program || holder.programSource != item.node->shaderSource)
                acquireProgram(holder, item.node, item.owner);
            program = holder.program;
        }
        out.append(nodeCommand(item.node, item.owner, program, item.ports, outputs, fed,
                               rn.width, rn.height, scope, uploaded));
        for (int k : freedAfter[i])
            giveBack(k);
    }

    memo.insert(key, {owner.data(), node->id});
    instanceRenders++;
    return true;
}
