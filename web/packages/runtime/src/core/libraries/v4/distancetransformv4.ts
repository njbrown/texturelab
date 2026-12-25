// Ported from src/texturelab/libraries/v4/distancetransformv4.cpp.
// Keep the props in sync with the C++ when either changes.
//
// Distance Transform for library v4: with Tiling on, the default for a new
// node, the distance to the nearest shape goes round the tile's edges. The
// passes are in ../v3/distancetransform.ts.

import type { BoolProp } from "../../props.js";
import { DistanceTransformNode } from "../v3/distancetransform.js";

export class DistanceTransformV4Node extends DistanceTransformNode {
    override init(): void {
        super.init();
        this.addBoolProp("tiling", "Tiling", true);
    }

    protected override tiles(): boolean {
        const tiling = this.getProp("tiling") as BoolProp | undefined;
        return tiling ? tiling.value : true;
    }
}
