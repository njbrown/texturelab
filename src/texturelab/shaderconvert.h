#pragma once

// Convert to Custom Shader (spec §B3.5): a single-pass library node becomes
// a shader texture holding the node's own code, with an interface generated
// from its inputs and props. The code and the uniform names stay exactly as
// the library node had them, so the converted node renders pixel for pixel
// the same.

#include "models.h"
#include "shadertexture.h"

#include <QJsonObject>
#include <QMap>
#include <QString>

namespace shaderconvert {

// Why `node` can't be converted (multi-pass, CPU or format nodes); empty
// when it can.
QString unsupportedReason(const TextureNodePtr& node);

struct Conversion {
    ShaderDefinition definition;
    QString code;
    // The library node's input and prop names -> the interface's ids, to
    // carry connections, values and variable links over.
    QMap<QString, QString> inputIds;
    QMap<QString, QString> paramIds;
};

// The shader for `node`. Parameter defaults come from `defaults`, a fresh
// node of the same type (the library's defaults), so the shader is reusable;
// `node`'s own values become the instance's overrides. A null `defaults`
// uses `node`'s current values.
Conversion fromNode(const TextureNodePtr& node,
                    const TextureNodePtr& defaults = {});

// The overrides for a @texture node using the conversion, so it holds
// `node`'s values: each one that differs from the shader's default.
QJsonObject overridesFor(const Conversion& conversion, const TextureNodePtr& node);

// A @texture node using `shaderTextureId` in place of `node`: same id,
// position, seed and export name, with `node`'s values as overrides. Not
// added to any graph; it binds when added to one in a document.
TextureNodePtr makeInstance(const Conversion& conversion, const TextureNodePtr& node,
                            const QString& shaderTextureId);

// `code` with the indentation every non-blank line shares removed (library
// sources are indented raw strings), and leading/trailing blank lines
// dropped.
QString dedent(const QString& code);

} // namespace shaderconvert
