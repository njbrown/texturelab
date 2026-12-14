// Graph textures used as nodes (spec §A6, phase 4w). Mirrors
// TextureInstanceNode::bindGraph (src/texturelab/textureinstancenode.cpp)
// and the renderer's expansion (graphics/texturerenderer_instances.cpp):
//
// - An instance's input ports are the child's @graphinput node ids, its
//   output ports the child's output node ids, its props the child's exposed
//   variables keyed by variable id: all in the order of the child's
//   "interface" (as the desktop wrote it into graph.json).
// - Evaluating expands every instance into a fresh copy of the child:
//   the instance's values go into the copy's variables (and from there into
//   the linked props), each inner node's seed becomes host seed + offset +
//   its own, a wired graph input reads what feeds that port (an unwired one
//   renders its own default, never its "preview" input), and the instance's
//   ports read the copy's output nodes. Nested instances expand in place.
//
// The web doesn't memoise identical instances (the desktop does); the
// pixels are the same.

import { isObject } from "./json.js";
import type { ChannelRef, ParseOptions, TextureConnection, TextureDocument } from "./document.js";
import { TextureNode } from "./node.js";
import type { AnyProp } from "./props.js";
import { applyVariable, clampValue, readFrom, writeTo, type TextureVariable } from "./variables.js";

export const TEXTURE_INSTANCE_TYPE = "@texture";
const GRAPH_INPUT = "@graphinput";
const OUTPUT = "output";

/** As TextureDocument::kMaxNestingDepth and TextureRenderer::kMaxExpandedNodes. */
export const MAX_NESTING_DEPTH = 16;
export const MAX_EXPANDED_NODES = 5000;

export interface GraphInterface {
    inputs: { id: string; name: string }[];
    outputs: { id: string; name: string }[];
    parameters: { id: string; name: string; type: string; optionsHash?: string }[];
}

/** A graph texture of the package, for the nodes using it. */
export interface GraphTexture {
    id: string;
    name: string;
    /** graph.json, asset refs already mapped. */
    json: Record<string, unknown>;
    iface: GraphInterface;
}

/**
 * The package's graph textures, by id. Parses each once as the template
 * instances bind against (its variables and their props).
 */
export class GraphTextures {
    private readonly templates = new Map<string, TextureDocument>();
    readonly textures: ReadonlyMap<string, GraphTexture>;
    private readonly parse: (json: Record<string, unknown>, options: ParseOptions) => TextureDocument;

    constructor(
        textures: ReadonlyMap<string, GraphTexture>,
        parse: (json: Record<string, unknown>, options: ParseOptions) => TextureDocument,
    ) {
        this.textures = textures;
        this.parse = parse;
    }

    get(id: string): GraphTexture | undefined {
        return this.textures.get(id);
    }

    /** A fresh copy of the texture, for one expansion. */
    load(id: string, options: ParseOptions): TextureDocument {
        return this.parse(this.textures.get(id)!.json, options);
    }

    template(id: string, options: ParseOptions): TextureDocument {
        let doc = this.templates.get(id);
        if (!doc) {
            doc = this.load(id, options);
            this.templates.set(id, doc);
        }
        return doc;
    }
}

export function parseInterface(json: unknown): GraphInterface {
    const o = isObject(json) ? json : {};
    const list = (v: unknown) => (Array.isArray(v) ? v.filter(isObject) : []);
    const str = (v: unknown) => (typeof v === "string" ? v : "");
    return {
        inputs: list(o.inputs).map((p) => ({ id: str(p.id), name: str(p.name) })),
        outputs: list(o.outputs).map((p) => ({ id: str(p.id), name: str(p.name) })),
        parameters: list(o.parameters).map((p) => ({
            id: str(p.id),
            name: str(p.name),
            type: str(p.type),
            ...(typeof p.optionsHash === "string" ? { optionsHash: p.optionsHash } : {}),
        })),
    };
}

/** The interface of a graph.json without one: ports top to bottom, then by id. */
export function interfaceFromGraph(json: Record<string, unknown>): GraphInterface {
    const scene = isObject(json.scene) && isObject(json.scene.nodes) ? json.scene.nodes : {};
    const pos = (id: string) => {
        const p = scene[id];
        return isObject(p) ? { x: Number(p.x) || 0, y: Number(p.y) || 0 } : { x: 0, y: 0 };
    };
    const nodes = (Array.isArray(json.nodes) ? json.nodes : []).filter(isObject);
    const byPosition = (a: Record<string, unknown>, b: Record<string, unknown>) => {
        const pa = pos(String(a.id)),
            pb = pos(String(b.id));
        if (pa.y !== pb.y) return pa.y - pb.y;
        if (pa.x !== pb.x) return pa.x - pb.x;
        return String(a.id) < String(b.id) ? -1 : 1;
    };
    const ports = (type: string) =>
        nodes
            .filter((n) => n.typeName === type)
            .sort(byPosition)
            .map((n) => ({ id: String(n.id), name: "" }));
    const parameters = (Array.isArray(json.variables) ? json.variables : [])
        .filter(isObject)
        .filter((v) => v.exposed !== false)
        .map((v) => ({ id: String(v.id ?? ""), name: "", type: "" }));
    return { inputs: ports(GRAPH_INPUT), outputs: ports(OUTPUT), parameters };
}

function cloneProp(prop: AnyProp): AnyProp {
    const copy = Object.assign(Object.create(Object.getPrototypeOf(prop)), prop) as AnyProp;
    copy.setValue(prop.getValue());
    return copy;
}

/** A graph texture used as a node. */
export class GraphInstanceNode extends TextureNode {
    refTextureId = "";
    graph: GraphTexture | null = null;
    /** Why it can't expand (missing texture, a cycle, too deep); it renders black. */
    problem: string | null = null;
    /** What bind() parsed with: the expansion parses the child the same way. */
    options: ParseOptions = {};
    /** The child's variables, by id, for the props. */
    readonly variables = new Map<string, TextureVariable>();

    constructor() {
        super();
        this.typeName = TEXTURE_INSTANCE_TYPE;
        this.title = "Missing Texture";
    }

    override get unsupportedReason(): string | null {
        return this.problem;
    }

    /** Ports and props from the child's interface, applying the saved overrides. */
    bind(graphs: GraphTextures | undefined, overrides: Record<string, unknown>, options: ParseOptions): void {
        this.inputs = [];
        this.outputs = [];
        this.props.clear();
        this.variables.clear();
        this.graph = graphs?.get(this.refTextureId) ?? null;
        const stack = options.graphStack ?? [];
        if (!this.graph || !graphs) {
            this.outputs = ["output"];
            this.problem = "the texture it uses is missing";
            return;
        }
        this.title = this.graph.name;
        this.inputs = this.graph.iface.inputs.map((p) => p.id);
        this.outputs = this.graph.iface.outputs.map((p) => p.id);
        if (!this.outputs.length) this.outputs = ["output"];
        if (stack.includes(this.refTextureId)) {
            this.problem = "using its texture here would make a cycle";
            return;
        }
        if (stack.length >= MAX_NESTING_DEPTH) {
            this.problem = `textures can only be nested ${MAX_NESTING_DEPTH} levels deep`;
            return;
        }
        this.problem = null;
        this.options = { ...options, graphStack: [...stack, this.refTextureId] };
        const template = graphs.template(this.refTextureId, this.options);

        let order = 0;
        for (const param of this.graph.iface.parameters) {
            const variable = template.variables.find((v) => v.id === param.id);
            const link = variable?.links[0];
            const source = link ? template.nodes.get(link.nodeId)?.getProp(link.propName) : undefined;
            if (!variable || !source) continue;
            const prop = cloneProp(source);
            prop.name = param.id;
            prop.displayName = variable.displayName || variable.name;
            prop.group = null;
            prop.order = order++;
            writeTo(variable, prop);
            const o = overrides[param.id];
            const sameOptions = !param.optionsHash || !isObject(o) || !("optionsHash" in o) || o.optionsHash === param.optionsHash;
            if (isObject(o) && (!param.type || o.type === param.type) && sameOptions) {
                const probe = { ...variable };
                prop.fromJsonValue(o.value);
                probe.value = clampValue(variable, readFrom(variable, prop));
                writeTo(probe, prop);
            }
            this.props.set(param.id, prop);
            this.variables.set(param.id, variable);
        }
    }
}

/** How many nodes the instance expands to (TextureRenderer::expandedCount). */
function expandedCount(node: GraphInstanceNode, graphs: GraphTextures, depth: number): number {
    if (!node.graph || node.problem) return 1;
    if (depth > MAX_NESTING_DEPTH) return MAX_EXPANDED_NODES + 1;
    let count = 0;
    for (const inner of graphs.template(node.refTextureId, node.options).nodes.values()) {
        count += inner instanceof GraphInstanceNode ? expandedCount(inner, graphs, depth + 1) : 1;
        if (count > MAX_EXPANDED_NODES) return MAX_EXPANDED_NODES + 1;
    }
    return count;
}

/**
 * The document with every graph instance expanded in place: what the
 * evaluator draws. The document itself if it has none. Host nodes stay the
 * same objects; inner ones are fresh copies with ids `<instance>/<id>`.
 */
export function flattenInstances(doc: TextureDocument, graphs: GraphTextures | undefined): TextureDocument {
    if (!graphs || ![...doc.nodes.values()].some((n) => n instanceof GraphInstanceNode)) return doc;

    const nodes = new Map<string, TextureNode>();
    const connections: TextureConnection[] = [];

    // Places `texture`'s nodes and returns where each node's port ends up.
    // `aliases`: graph inputs wired from outside, and what feeds them.
    const place = (
        texture: TextureDocument,
        prefix: string,
        seedOffset: number,
        aliases: Map<string, ChannelRef>,
        isHost: boolean,
        depth: number,
    ): ((nodeId: string, port: string) => ChannelRef | undefined) => {
        const into = new Map<string, TextureConnection[]>();
        for (const c of texture.connections) into.set(c.rightNodeId, [...(into.get(c.rightNodeId) ?? []), c]);
        const expanded = new Map<string, (nodeId: string, port: string) => ChannelRef | undefined>();

        const portOf = (nodeId: string, port: string): ChannelRef | undefined => {
            const node = texture.nodes.get(nodeId);
            if (!node) return undefined;
            const alias = aliases.get(nodeId);
            if (alias && node.typeName === GRAPH_INPUT) return alias;
            if (node instanceof GraphInstanceNode && !node.problem) {
                let inner = expanded.get(nodeId);
                if (!inner) {
                    inner = expand(node);
                    expanded.set(nodeId, inner);
                }
                return inner(port, "output");
            }
            return { node: prefix + nodeId, port };
        };

        const expand = (instance: GraphInstanceNode) => {
            const child = graphs.load(instance.refTextureId, instance.options);
            // The instance's values into the copy's variables, and on into
            // the linked props (nested instances' props included).
            for (const variable of child.variables) {
                const prop = instance.props.get(variable.id);
                if (!prop) continue;
                variable.value = clampValue(variable, readFrom(variable, prop));
                applyVariable(variable, child.nodes);
            }
            const childAliases = new Map<string, ChannelRef>();
            for (const c of into.get(instance.id) ?? []) {
                const src = portOf(c.leftNodeId, c.leftNodeOutput);
                if (src) childAliases.set(c.rightNodeInput, src);
            }
            return place(child, `${prefix}${instance.id}/`, seedOffset + instance.randomSeed, childAliases, false, depth + 1);
        };

        // Instances that can't expand render black, as nodes of their own.
        for (const node of texture.nodes.values()) {
            if (!(node instanceof GraphInstanceNode) || node.problem) continue;
            if (depth === 0 && expandedCount(node, graphs, 1) > MAX_EXPANDED_NODES)
                node.problem = `it expands to more than ${MAX_EXPANDED_NODES} nodes`;
        }

        for (const node of texture.nodes.values()) {
            if (node instanceof GraphInstanceNode && !node.problem) continue;
            if (node.typeName === GRAPH_INPUT && aliases.has(node.id)) continue;
            if (!isHost) {
                node.id = prefix + node.id;
                node.randomSeed += seedOffset;
            }
            nodes.set(node.id, node);
        }
        for (const c of texture.connections) {
            const right = texture.nodes.get(c.rightNodeId);
            if (!right || (right instanceof GraphInstanceNode && !right.problem)) continue;
            // A graph input's "preview" is test content for the texture on
            // its own; inside a host it's never drawn.
            if (!isHost && right.typeName === GRAPH_INPUT) continue;
            if (right.typeName === GRAPH_INPUT && aliases.has(c.rightNodeId)) continue;
            const left = portOf(c.leftNodeId, c.leftNodeOutput);
            if (!left) continue;
            connections.push({
                leftNodeId: left.node,
                leftNodeOutput: left.port,
                rightNodeId: prefix + c.rightNodeId,
                rightNodeInput: c.rightNodeInput,
            });
        }
        return (nodeId, port) => portOf(nodeId, texture.nodes.get(nodeId)?.resolveOutput(port) ?? port);
    };

    // Inner node ids are rewritten as they're placed; the host's aren't.
    const hostPorts = place(doc, "", 0, new Map(), true, 0);
    const textureChannels: TextureDocument["textureChannels"] = {};
    for (const [channel, ref] of Object.entries(doc.textureChannels)) {
        const node = doc.nodes.get(ref.node);
        const mapped = node && node.outputs.includes(ref.port) ? hostPorts(ref.node, ref.port) : undefined;
        textureChannels[channel as keyof typeof textureChannels] = mapped ?? ref;
    }
    return { ...doc, nodes, connections, textureChannels };
}
