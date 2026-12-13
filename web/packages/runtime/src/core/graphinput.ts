// Mirrors GraphInputNode (src/texturelab/graphinputnode.h): a texture's input
// port (spec A-3b). A texture rendered on its own shows the input's preview:
// what's connected to its preview input, else the colour the author set, else
// black for a colour, mid grey for a grayscale, a flat normal.

import { QColor } from "./color.js";
import { TextureNode } from "./node.js";

export const GRAPH_INPUT_TYPE = "@graphinput";

export const GRAPH_INPUT_KINDS = ["color", "grayscale", "normal"] as const;
export type GraphInputKind = (typeof GRAPH_INPUT_KINDS)[number];

export class GraphInputNode extends TextureNode {
    constructor() {
        super();
        this.typeName = GRAPH_INPUT_TYPE;
        this.title = "Graph Input";
        this.addStringProp("name", "Name", "input");
        this.addEnumProp("kind", "Kind", ["Color", "Grayscale", "Normal"]);
        this.addBoolProp("useFallback", "Custom Preview", false);
        this.addColorProp("fallback", "Preview Color", QColor(0, 0, 0));
        // Test content for the input, shown when the texture is viewed on its own.
        this.addInput("preview");
        // The same source as the desktop node's.
        this.shaderSource = `
vec4 process(vec2 uv)
{
    if (preview_connected)
        return texture(preview, uv);
    if (prop_useFallback)
        return prop_fallback;
    if (prop_kind == 1)
        return vec4(0.5, 0.5, 0.5, 1.0);
    if (prop_kind == 2)
        return vec4(0.5, 0.5, 1.0, 1.0);
    return vec4(0.0, 0.0, 0.0, 1.0);
}
`;
    }

    /** The port name a texture using this graph shows. */
    get portName(): string {
        return String(this.getProp("name")?.getValue() ?? "");
    }

    get kind(): GraphInputKind {
        return GRAPH_INPUT_KINDS[Number(this.getProp("kind")?.getValue() ?? 0)] ?? "color";
    }

    /** Files store the kind by name ("grayscale"), not by index. */
    readProperties(props: Record<string, unknown>): void {
        for (const [key, value] of Object.entries(props)) {
            if (key === "kind") {
                const index = GRAPH_INPUT_KINDS.indexOf(value as GraphInputKind);
                this.getProp("kind")?.fromJsonValue(index >= 0 ? index : 0);
            } else {
                this.getProp(key)?.fromJsonValue(value);
            }
        }
    }
}
