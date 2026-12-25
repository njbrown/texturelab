// Ported from src/texturelab/libraries/v4/bevelv4.cpp.
// Keep the props in sync with the C++ when either changes.
//
// Bevel V2 for library v4: with Tiling on, the default for a new node, the
// distance to the nearest edge goes round the tile's edges. The passes are
// in ../v3/bevelv2.ts.

import type { BoolProp } from "../../props.js";
import { BevelV2Node } from "../v3/bevelv2.js";

export class BevelV4Node extends BevelV2Node {
    override init(): void {
        super.init();
        this.addBoolProp("tiling", "Tiling", true);
    }

    protected override tiles(): boolean {
        const tiling = this.getProp("tiling") as BoolProp | undefined;
        return tiling ? tiling.value : true;
    }
}
