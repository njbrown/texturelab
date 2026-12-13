#pragma once

// The `@graphinput` node (spec §A5, §A7.3): an input of a graph texture.
// When the texture is used as a node in another (phase 4) it stands for
// what the host wires into that port. Viewed on its own, it renders a
// preview: a default for its kind (black for colour, mid grey for
// grayscale, a flat normal) or a colour the user picks.

#include "models.h"

class GraphInputNode : public TextureNode {
public:
    static constexpr const char* kTypeName = "@graphinput";

    enum class Kind { Color = 0, Grayscale = 1, Normal = 2 };
    // As the file names them.
    static QString kindName(Kind kind);
    static Kind kindFromName(const QString& name);

    GraphInputNode();

    // The port's name in the texture's interface.
    QString portName() const;
    Kind kind() const;

    // "kind" is saved by name, as the interface names it.
    void readJson(const QJsonObject& nodeDef) override;
    void writeJson(QJsonObject& nodeDef) const override;
};
