#pragma once

// The `@texture` node (spec §A6.1, §B3.2): a node in a graph that uses a
// shader texture. Its ports and props come from the shader's interface and
// are keyed by the interface's stable ids, so renaming a parameter or port
// never breaks a graph. Only overrides (values that differ from the shader's
// defaults) are saved.
//
// Drift (the shader's interface changed under the node) never edits the
// graph: a connection to an input the shader no longer has keeps a "missing"
// port, an override for a removed parameter or one whose type changed is
// kept but ignored. Undoing the interface edit heals all of it.

#include "models.h"

#include <QJsonObject>
#include <QSet>
#include <QWeakPointer>

class ShaderInstanceNode : public TextureNode {
public:
    static constexpr const char* kTypeName = "@texture";

    ShaderInstanceNode();
    ~ShaderInstanceNode() override;

    // The shader texture's package id ("tex_…").
    QString refTextureId;
    // What the node was last bound to (null when the shader is missing).
    QWeakPointer<TextureProject> shaderTexture;
    quint64 boundRevision = 0;

    bool isShaderInstance() const override { return true; }
    QString inputUniformName(const QString& port) const override;
    QString propUniformName(const QString& prop) const override;
    QString inputLabel(const QString& port) const override;
    bool isInputMissing(const QString& port) const override;
    // Output ports are the shader's output ids, in its order (the MRT
    // locations); "output" in a file means the first.
    QString outputLabel(const QString& port) const override;
    void setUsedOutputs(const QSet<QString>& ports) override;
    QStringList missingOutputs() const override;

    // (Re)builds the ports and props from `shader`'s interface, keeping the
    // current overrides. `connectedInputs` are the input ports something is
    // wired into: those survive as missing ports when the shader drops them.
    // A null `shader` (the ref is missing) keeps the node as it is, with
    // every port missing.
    void bind(const TextureProjectPtr& shader, const QSet<QString>& connectedInputs);
    // Bound to a shader texture that is still there.
    bool isBound() const { return !shaderTexture.isNull(); }

    // param id -> {type, value}: what the node's props hold that differs
    // from the shader's defaults, plus overrides kept for parameters it no
    // longer has (or has with another type).
    QJsonObject overrides() const;
    // Before binding (load, paste): the overrides to apply.
    void setOverrides(const QJsonObject& overrides);

    // For the Properties panel and the graph: why some overrides or ports
    // are being ignored.
    QStringList driftWarnings() const;

    // The node's file form (spec §B3.2): {"typeName": "@texture", "id",
    // "ref": {"texture"}, "seedOffset", "overrides", …}. readJson takes the
    // ref, seed, overrides and unknown keys; id, exportName and position
    // are the caller's, as for every node.
    void readJson(const QJsonObject& nodeDef) override;
    void writeJson(QJsonObject& nodeDef) const override;

    // Keys on the saved node this version doesn't know.
    QJsonObject unknownKeys;

private:
    // The overrides that apply to no current parameter, verbatim.
    QJsonObject keptOverrides;
    // What the props were built from: an override is a value different from
    // the default it was bound with.
    QMap<QString, QJsonValue> boundDefaults;
    QMap<QString, QString> propNames;  // param id -> GLSL name
    QMap<QString, QString> inputNames; // input id -> GLSL name
    QMap<QString, QString> inputLabels;
    QSet<QString> missingInputs;
    QMap<QString, QString> outputLabels;
    QStringList usedMissingOutputs;
    QStringList typeMismatches;
    // Props dropped by a rebind. The Properties panel may still hold them
    // until it refreshes, so they're freed with the node.
    QList<Prop*> retiredProps;
};

typedef QSharedPointer<ShaderInstanceNode> ShaderInstanceNodePtr;
