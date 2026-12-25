#include "../../models.h"
#include "../../props.h"
#include "../libv4.h"

// Bevel V2 for library v4. The v3 node measured the distance to the nearest
// edge inside the image only, so a shape that reached the image's border, or
// lay near it, was bevelled as if nothing lay beyond: on a tiling texture
// that put a ridge or a flat along the seam. With Tiling on, the default for
// a new node, the distance goes round the tile's edges. An upgraded v3 graph
// gets it off and renders as it did (see the migrator's table).
void BevelV4Node::init()
{
    BevelV2Node::init();
    this->addBoolProp("tiling", "Tiling", true);
}

bool BevelV4Node::tiles()
{
    auto prop = static_cast<BoolProp*>(this->getProp("tiling"));
    return prop ? prop->value : true;
}
