#include "../../models.h"
#include "../../props.h"
#include "../libv4.h"

// Distance Transform for library v4. The v3 node measured the distance to
// the nearest shape inside the image only, so near the image's border it
// did not see a shape just across it: on a tiling texture the field had a
// crease along the seam. With Tiling on, the default for a new node, the
// distance goes round the tile's edges. An upgraded v3 graph gets it off and
// renders as it did (see the migrator's table).
void DistanceTransformV4Node::init()
{
    DistanceTransformNode::init();
    this->addBoolProp("tiling", "Tiling", true);
}

bool DistanceTransformV4Node::tiles()
{
    auto prop = static_cast<BoolProp*>(this->getProp("tiling"));
    return prop ? prop->value : true;
}
