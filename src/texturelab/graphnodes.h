#pragma once

// The graph view's node for a TextureNode: title, ports and badge. Every
// place that puts a node in a scene (loading a graph, add, paste, undoing a
// delete) builds it here, so @texture nodes get their shader's port labels
// everywhere.

#include "models.h"

#include <nodegraph.h>
#include <graph/scene.h>

nodegraph::NodePtr createGraphNode(const TextureNodePtr& node);

// Brings an existing graph node in line with its TextureNode: title, input
// ports (connections to kept ports stay) and the shader badge. `error`
// marks a shader that failed to compile.
void syncGraphNode(const nodegraph::NodePtr& gnode, const TextureNodePtr& node,
                   bool error = false);
