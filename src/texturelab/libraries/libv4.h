#pragma once

#include "../models.h"
#include "libv3.h"

// Node library v4 (0.5.0). Nodes that are new in v4, and v4's own versions of
// older nodes. A node that renders differently from its predecessor lives
// here under the same type name, so v1-v3 graphs keep the class, and the
// pixels, they were made with (see createLibraryV4()).

// Tile Sampler that wraps around the tile on every side, reads all of its
// maps at the instance's position, takes a per-instance colour map and only
// visits the instances that can reach a pixel.
class TileSamplerV4Node : public TextureNode {
public:
    void init() override;
};

// Map Range with an option to clamp its output to the output range.
class MapRangeV4Node : public TextureNode {
public:
    void init() override;
};

// Bevel V2 that can measure its distances round the tile's edges, so a bevel
// meets itself across the seam.
class BevelV4Node : public BevelV2Node {
public:
    void init() override;

protected:
    bool tiles() override;
};

// Distance Transform that can measure round the tile's edges.
class DistanceTransformV4Node : public DistanceTransformNode {
public:
    void init() override;

protected:
    bool tiles() override;
};

// Stripes with smooth edges, that can lean either way.
class StripesV4Node : public TextureNode {
public:
    void init() override;
};

// Directional Scratches with an "Any" angle: scratches in many directions.
class DirectionalScratchesV4Node : public TextureNode {
public:
    void init() override;
};

// A clump of tapered strands: hair locks, grass tufts, fibres.
class StrandsNode : public TextureNode {
public:
    void init() override;
};
