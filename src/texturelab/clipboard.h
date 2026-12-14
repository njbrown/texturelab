#pragma once

#include "models.h"
#include <QList>

struct ShaderLibrary;

// A variable link on a pasted node's prop, re-established on paste only if
// the variable exists in the target project and accepts the prop.
struct PastedVariableLink {
    QString variableId;
    VariableLink link; // with the pasted node's new id
};

// Nodes using other textures (@texture) carry those textures along, and the
// textures they use in turn (spec §A9 "Clipboard"): pasted into a file that
// doesn't have one, a copy of it is added (so are the shader libraries the
// shaders include, outLibraries, when the file has none of that name) (outTextures, new ids; the paste
// command adds them to the document). A file that has the texture uses its
// own.
class Clipboard {
public:
    static void copyItems(TextureProjectPtr project,
                          const QList<QString>& nodeIds,
                          const QList<QString>& frameIds,
                          const QList<QString>& commentIds);

    static bool pasteItems(TextureProjectPtr project,
                           QPointF viewCenter,
                           QList<TextureNodePtr>& outNodes,
                           QList<ConnectionPtr>& outConnections,
                           QList<CommentPtr>& outComments,
                           QList<FramePtr>& outFrames,
                           QList<PastedVariableLink>* outLinks = nullptr,
                           QList<TextureProjectPtr>* outTextures = nullptr,
                           QList<ShaderLibrary>* outLibraries = nullptr);

    static bool hasData();

private:
    static const QString PREFIX;
};
