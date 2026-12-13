// Mirrors TextureNode in src/texturelab/models.h. Ported node classes extend
// this and fill it in from init(), using the same add*Prop calls as the C++.

import type { Color } from "./color.js";
import type { NodeRenderContext, NodeTextureRenderer } from "./gl/noderenderer.js";
import type { Gradient } from "./gradient.js";
import {
    BoolProp,
    ColorProp,
    CurveProp,
    EnumProp,
    FloatProp,
    GradientProp,
    ImageProp,
    IntProp,
    PropertyGroup,
    StringProp,
    type AnyProp,
    type PropType,
} from "./props.js";

const PROP_UNIFORM_TYPES: Partial<Record<PropType, string>> = {
    int: "int",
    float: "float",
    bool: "bool",
    enum: "int",
    color: "vec4",
    gradient: "Gradient",
    image: "sampler2D",
    curve: "Curve",
};

export class TextureNode {
    id = "";
    typeName = "";
    title = "";

    inputs: string[] = [];
    /** Output ports, the first being the one a plain connection reads. */
    outputs: string[] = ["output"];

    randomSeed = 0;
    exportName = "";

    props = new Map<string, AnyProp>();
    propertyGroups: PropertyGroup[] = [];

    shaderSource = "";
    /** Clamp the result to 0..1 (every library node does; shader textures choose). */
    clampOutput = true;

    // Set by nodes the desktop app renders on the CPU (v2 bevel/floodfill).
    usesCpuProcessing = false;

    /**
     * Non-null when this node needs a renderer the web runtime doesn't have
     * yet. Evaluation reports these up front instead of rendering something
     * wrong.
     */
    get unsupportedReason(): string | null {
        if (this.usesCpuProcessing && !this.cpuProcess) return "CPU-processed node is not ported to the web runtime yet";
        return null;
    }

    init(): void {}

    // Override to provide a custom renderer for multi-pass or non-standard
    // rendering. Nodes without one render their shaderSource in one pass.
    createRenderer?(): NodeTextureRenderer<any>;

    // Override to provide render-time data (plain values) for the renderer.
    createRenderData?(): unknown;

    // CPU path for nodes with usesCpuProcessing (v2 bevel/floodfill). Must
    // write its result to ctx.outputTexture.
    cpuProcess?(ctx: NodeRenderContext): void;

    /** The sampler uniform for an input port. Ports are named after their uniform, except on `@texture` nodes. */
    inputUniformName(port: string): string {
        return port;
    }

    /** The uniform for the prop stored under `key`, without its prop_ prefix. */
    propUniformName(key: string): string {
        return this.props.get(key)?.name ?? key;
    }

    /** The uniforms declared ahead of shaderSource (TextureRenderer::buildShaderForNode). */
    uniformDeclarations(): string {
        let decls = "";
        for (const input of this.inputs) {
            const name = this.inputUniformName(input);
            decls += `uniform sampler2D ${name};\n`;
            decls += `uniform bool ${name}_connected;\n`;
        }
        for (const [key, prop] of this.props) {
            const type = PROP_UNIFORM_TYPES[prop.type];
            if (type) decls += `uniform ${type} prop_${this.propUniformName(key)};\n`;
        }
        return decls;
    }

    /**
     * The port a connection or channel naming `port` reads: "output" (the
     * file's default) and "" name the first output. Like
     * TextureNode::resolveOutput.
     */
    resolveOutput(port: string): string {
        if (this.outputs.includes(port)) return port;
        if (port === "" || port === "output") return this.outputs[0] ?? "output";
        return port;
    }

    /**
     * GLSL names of the outputs a multi-output shader writes (`out_<name>`),
     * in location order; null for the usual single `vec4 process`.
     */
    multiOutputNames(): string[] | null {
        return null;
    }

    /**
     * Shared shader library code (spec §B3.4) placed after the built-in
     * libraries and before the declarations; empty for library nodes.
     */
    includeSource(): string {
        return "";
    }

    addInput(inputName: string): void {
        this.inputs.push(inputName);
    }

    setShaderSource(source: string): void {
        this.shaderSource = source;
    }

    getProp(name: string): AnyProp | undefined {
        return this.props.get(name);
    }

    hasProp(name: string): boolean {
        return this.props.has(name);
    }

    createGroup(name: string): PropertyGroup {
        const group = new PropertyGroup();
        group.name = name;
        this.propertyGroups.push(group);
        return group;
    }

    private register<T extends AnyProp>(prop: T, name: string, displayName: string): T {
        prop.name = name;
        prop.displayName = displayName;
        prop.order = this.props.size;
        this.props.set(name, prop);
        return prop;
    }

    // C++ declares the min/max/step params as ints; values are truncated.
    addIntProp(name: string, displayName: string, defaultVal = 1, minVal = 1, maxVal = 100, increment = 1): IntProp {
        const prop = new IntProp();
        prop.minValue = Math.trunc(minVal);
        prop.maxValue = Math.trunc(maxVal);
        prop.step = Math.trunc(increment);
        prop.value = Math.trunc(defaultVal);
        return this.register(prop, name, displayName);
    }

    addFloatProp(name: string, displayName: string, defaultVal = 1, minVal = 1, maxVal = 100, increment = 1): FloatProp {
        const prop = new FloatProp();
        prop.minValue = minVal;
        prop.maxValue = maxVal;
        prop.step = increment;
        prop.value = defaultVal;
        return this.register(prop, name, displayName);
    }

    addBoolProp(name: string, displayName: string, defaultVal = false): BoolProp {
        const prop = new BoolProp();
        prop.value = defaultVal;
        return this.register(prop, name, displayName);
    }

    addEnumProp(name: string, displayName: string, values: string[]): EnumProp {
        const prop = new EnumProp();
        prop.values = [...values];
        prop.index = 0;
        return this.register(prop, name, displayName);
    }

    addColorProp(name: string, displayName: string, defaultVal: Color): ColorProp {
        const prop = new ColorProp();
        prop.value = { ...defaultVal };
        return this.register(prop, name, displayName);
    }

    addStringProp(name: string, displayName: string, defaultVal = ""): StringProp {
        const prop = new StringProp();
        prop.value = defaultVal;
        return this.register(prop, name, displayName);
    }

    addGradientProp(name: string, displayName: string, defaultVal: Gradient): GradientProp {
        const prop = new GradientProp();
        prop.value = defaultVal.clone();
        return this.register(prop, name, displayName);
    }

    addImageProp(name: string, displayName: string): ImageProp {
        return this.register(new ImageProp(), name, displayName);
    }

    addCurveProp(name: string, displayName: string): CurveProp {
        return this.register(new CurveProp(), name, displayName);
    }
}

/**
 * Base the port-node scaffolder gives nodes whose C++ class has a custom
 * NodeTextureRenderer. Their init() (inputs/props) is ported so files load and
 * validate; once the renderer is ported, extend TextureNode and implement
 * createRenderer()/createRenderData() instead.
 */
export class MultiPassNode extends TextureNode {
    override get unsupportedReason(): string | null {
        return "multi-pass node is not ported to the web runtime yet";
    }
}
