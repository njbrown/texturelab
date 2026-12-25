// Parsing and loading of .texture files. Mirrors Project::loadTextureFromJson
// (src/texturelab/project.cpp) and LibraryVersionMigrator's version detection.
//
// Loading never migrates: a file renders with the library it was saved with,
// like the desktop app does when the user declines the upgrade.

import { getInt, getLong, isObject } from "./json.js";
import type { Library } from "./libraries/library.js";
import { createLibraryV2, createLibraryV3, createLibraryV4 } from "./libraries/registry.js";
import type { TextureNode } from "./node.js";
import { GRAPH_INPUT_TYPE, GraphInputNode } from "./graphinput.js";
import { SHADER_INSTANCE_TYPE, ShaderInstanceNode, type ShaderTexture } from "./shader.js";
import { GraphInstanceNode, type GraphTextures } from "./graphinstance.js";
import {
    applyVariable,
    clampValue,
    loadPresets,
    loadVariables,
    type TextureVariable,
    type VariablePreset,
    type VariableValue,
} from "./variables.js";

export type LibraryVersion = "v1" | "v2" | "v3" | "v4";

export const TEXTURE_CHANNELS = ["albedo", "normal", "metalness", "roughness", "height", "alpha", "ao"] as const;
export type TextureChannel = (typeof TEXTURE_CHANNELS)[number];

export class TextureParseError extends Error {
    override name = "TextureParseError";
}

export interface TextureConnection {
    leftNodeId: string;
    /** The left node's output port ("output" unless the file names another). */
    leftNodeOutput: string;
    rightNodeId: string;
    rightNodeInput: string;
}

/** A node's output port: what a channel shows. */
export interface ChannelRef {
    node: string;
    port: string;
}

/** A loaded .texture graph, ready to evaluate. */
export interface TextureDocument {
    libraryVersion: LibraryVersion;
    /** Resolution the file was saved with (power of two, 32..4096). */
    width: number;
    height: number;
    randomSeed: number;
    nodes: Map<string, TextureNode>;
    connections: TextureConnection[];
    /** Channel -> node output, from editor.textureChannels. */
    textureChannels: Partial<Record<TextureChannel, ChannelRef>>;
    exportFilePattern: string;
    /** typeNames the library couldn't create; those nodes were skipped. */
    skippedTypes: string[];
    /** Exposed variables, in display order. Their values are applied to the linked props. */
    variables: TextureVariable[];
    /** Named snapshots of the variables' values. */
    presets: VariablePreset[];
    /** Id of the preset the file was saved with selected, if any. */
    activePreset: string | null;
    /** The package's graph textures, for the `@texture` nodes using them. */
    graphs?: GraphTextures;
}

export interface ParseOptions {
    /** Reject files with more nodes than this. Default 2000. */
    maxNodes?: number;
    /**
     * Shader textures `@texture` nodes can use, by texture id. parseProject
     * fills this in from the package.
     */
    shaders?: ReadonlyMap<string, ShaderTexture>;
    /** Graph textures `@texture` nodes can use (phase 4w). parseProject fills this in. */
    graphs?: GraphTextures;
    /** @internal The graph textures being parsed, outermost first: a nested use of one is a cycle. */
    graphStack?: string[];
}

// v2 typeNames that were removed or renamed in v3 (oldTypeName != newTypeName
// in LibraryVersionMigrator's v2ToV3 table). Their presence in a file without
// a libraryVersion marks it as legacy.
const LEGACY_TYPE_NAMES = new Set([
    "floodfill",
    "floodfillsampler",
    "floodfilltobbox",
    "floodfilltocolor",
    "floodfilltogradient",
    "floodfilltorandomcolor",
    "floodfilltorandomintensity",
    "bevel",
    "perlin3d",
]);

function detectLibraryVersion(json: Record<string, unknown>, nodes: unknown[]): LibraryVersion {
    const str = typeof json.libraryVersion === "string" ? json.libraryVersion.trim().toLowerCase() : "";
    if (str === "v1" || str === "v2" || str === "v3" || str === "v4") return str;
    // A newer TextureLab's file: rendering it with this library would drop
    // the nodes it doesn't know, so refuse it as the desktop does.
    if (str !== "") throw new TextureParseError(`This file needs a newer version of TextureLab (node library ${str})`);

    // Every writer since v3 records its version: without one, the file is v3
    // at the latest (v2 if it has nodes v3 renamed).
    const legacy = nodes.some((n) => isObject(n) && LEGACY_TYPE_NAMES.has(String(n.typeName)));
    return legacy ? "v2" : "v3";
}

const libraries = new Map<LibraryVersion, Library>();

/** v1 and v2 both use createLibraryV2(), as in createLibraryForVersion(). */
export function libraryForVersion(version: LibraryVersion): Library {
    let lib = libraries.get(version);
    if (!lib) {
        lib = version === "v4" ? createLibraryV4() : version === "v3" ? createLibraryV3() : createLibraryV2();
        libraries.set(version, lib);
    }
    return lib;
}

/** Node typeNames this runtime can load for a library version. */
export function supportedNodes(version: LibraryVersion = "v4"): string[] {
    return [...libraryForVersion(version).items.keys()].sort();
}

/** Parse a .texture file (its JSON text, or the already-parsed object). */
export function parseTexture(input: string | object, options: ParseOptions = {}): TextureDocument {
    let json: unknown = input;
    if (typeof input === "string") {
        try {
            json = JSON.parse(input);
        } catch (e) {
            throw new TextureParseError(`Not valid JSON: ${(e as Error).message}`);
        }
    }
    if (!isObject(json)) throw new TextureParseError("Not a .texture file: expected a JSON object");
    if (!Array.isArray(json.nodes)) throw new TextureParseError("Not a .texture file: missing `nodes` array");

    const maxNodes = options.maxNodes ?? 2000;
    if (json.nodes.length > maxNodes) {
        throw new TextureParseError(`Too many nodes (${json.nodes.length}, limit ${maxNodes})`);
    }

    const libraryVersion = detectLibraryVersion(json, json.nodes);
    const lib = libraryForVersion(libraryVersion);

    const nodes = new Map<string, TextureNode>();
    const skippedTypes: string[] = [];

    for (const item of json.nodes) {
        if (!isObject(item)) continue;
        const typeName = typeof item.typeName === "string" ? item.typeName : "";
        const ref = isObject(item.ref) && typeof item.ref.texture === "string" ? item.ref.texture : "";
        if (typeName === SHADER_INSTANCE_TYPE && options.graphs?.get(ref)) {
            // A graph texture used as a node (spec §A6).
            const node = new GraphInstanceNode();
            node.id = typeof item.id === "string" ? item.id : "";
            node.exportName = typeof item.exportName === "string" ? item.exportName : "";
            node.refTextureId = ref;
            node.randomSeed = getLong(item.seedOffset);
            node.bind(options.graphs, isObject(item.overrides) ? item.overrides : {}, options);
            nodes.set(node.id, node);
            continue;
        }
        if (typeName === SHADER_INSTANCE_TYPE) {
            // Ports and props come from the shader texture (spec §B3.2).
            const node = new ShaderInstanceNode();
            node.id = typeof item.id === "string" ? item.id : "";
            node.exportName = typeof item.exportName === "string" ? item.exportName : "";
            node.refTextureId = isObject(item.ref) && typeof item.ref.texture === "string" ? item.ref.texture : "";
            node.randomSeed = getLong(item.seedOffset);
            node.bind(options.shaders?.get(node.refTextureId) ?? null, isObject(item.overrides) ? item.overrides : {});
            nodes.set(node.id, node);
            continue;
        }
        if (typeName === GRAPH_INPUT_TYPE) {
            const node = new GraphInputNode();
            node.id = typeof item.id === "string" ? item.id : "";
            node.exportName = typeof item.exportName === "string" ? item.exportName : "";
            node.randomSeed = getLong(item.randomSeed);
            node.readProperties(isObject(item.properties) ? item.properties : {});
            nodes.set(node.id, node);
            continue;
        }
        const node = lib.createNode(typeName);
        // Unknown/legacy typeName the resolved library can't build: skip it.
        if (!node) {
            skippedTypes.push(typeName);
            continue;
        }
        node.exportName = typeof item.exportName === "string" ? item.exportName : "";
        node.id = typeof item.id === "string" ? item.id : "";
        node.randomSeed = getLong(item.randomSeed);

        const props = isObject(item.properties) ? item.properties : {};
        for (const [key, value] of Object.entries(props)) {
            node.getProp(key)?.fromJsonValue(value);
        }

        nodes.set(node.id, node);
    }

    // Connections. Drop ones whose endpoints didn't load, and ones that would
    // close a cycle (older builds allowed cycles, which never finish rendering).
    const connections: TextureConnection[] = [];
    const upstream = new Map<string, string[]>(); // rightNodeId -> leftNodeIds
    const feedsInto = (from: string, to: string): boolean => {
        // does `from` (transitively) feed into `to`? i.e. is `from` upstream of `to`
        const stack = [to];
        const seen = new Set<string>();
        while (stack.length) {
            const id = stack.pop()!;
            if (id === from) return true;
            if (seen.has(id)) continue;
            seen.add(id);
            stack.push(...(upstream.get(id) ?? []));
        }
        return false;
    };

    for (const item of Array.isArray(json.connections) ? json.connections : []) {
        if (!isObject(item)) continue;
        const leftNodeId = String(item.leftNodeId ?? "");
        const rightNodeId = String(item.rightNodeId ?? "");
        const rightNodeInput = String(item.rightNodeInput ?? "");
        const leftNodeOutput =
            typeof item.leftNodeOutput === "string" && item.leftNodeOutput ? item.leftNodeOutput : "output";
        if (!nodes.has(leftNodeId) || !nodes.has(rightNodeId)) continue;
        if (feedsInto(rightNodeId, leftNodeId)) continue;

        // An input should hold one connection. Files with duplicates render in
        // an arbitrary order on desktop; keep the last one here.
        const existing = connections.findIndex(
            (c) => c.rightNodeId === rightNodeId && c.rightNodeInput === rightNodeInput,
        );
        if (existing >= 0) connections.splice(existing, 1);

        // A shader instance's ports are its output ids; "output" is the first.
        connections.push({
            leftNodeId,
            leftNodeOutput: nodes.get(leftNodeId)!.resolveOutput(leftNodeOutput),
            rightNodeId,
            rightNodeInput,
        });
        upstream.set(rightNodeId, [...(upstream.get(rightNodeId) ?? []), leftNodeId]);
    }

    // Project-wide render settings. Only accept resolutions the desktop
    // toolbar offers (powers of two, 32..4096).
    let width = 1024;
    const res = getInt(json.textureWidth, width);
    if (res >= 32 && res <= 4096 && (res & (res - 1)) === 0) width = res;

    const textureChannels: Partial<Record<TextureChannel, ChannelRef>> = {};
    const editor = isObject(json.editor) ? json.editor : {};
    const channels = isObject(editor.textureChannels) ? editor.textureChannels : {};
    for (const channel of TEXTURE_CHANNELS) {
        // A node id (legacy .texture) or {node, port} (.tlab graph, spec §A5).
        const value = channels[channel];
        const id = isObject(value) ? value.node : value;
        const port = isObject(value) && typeof value.port === "string" && value.port ? value.port : "output";
        if (typeof id === "string" && id) textureChannels[channel] = { node: id, port: nodes.get(id)?.resolveOutput(port) ?? port };
    }

    const exportObj = isObject(json.export) ? json.export : {};

    // Variables last: links are validated against the loaded nodes.
    const variables = loadVariables(json.variables, nodes);
    const presets = loadPresets(json.variablePresets, variables);
    const activeId = typeof json.activePreset === "string" ? json.activePreset : "";

    return {
        libraryVersion,
        width,
        height: width,
        randomSeed: getInt(json.randomSeed, 0),
        nodes,
        connections,
        textureChannels,
        exportFilePattern:
            typeof exportObj.filePattern === "string" ? exportObj.filePattern : "${project}_${name}",
        skippedTypes,
        variables,
        presets,
        activePreset: presets.some((p) => p.id === activeId) ? activeId : null,
        ...(options.graphs ? { graphs: options.graphs } : {}),
    };
}

/**
 * Apply a preset (by id or name): every variable it has a value for is set
 * (clamped) and written into its linked props. Returns the ids of the nodes
 * that changed; re-evaluate the document to see the result.
 */
export function applyPreset(doc: TextureDocument, idOrName: string): string[] {
    const preset = doc.presets.find((p) => p.id === idOrName) ?? doc.presets.find((p) => p.name === idOrName);
    if (!preset) throw new Error(`No preset "${idOrName}"`);
    const changed = new Set<string>();
    for (const variable of doc.variables) {
        if (!(variable.id in preset.values)) continue;
        variable.value = clampValue(variable, preset.values[variable.id]!);
        for (const id of applyVariable(variable, doc.nodes)) changed.add(id);
    }
    doc.activePreset = preset.id;
    return [...changed];
}

export function getVariable(doc: TextureDocument, name: string): TextureVariable | undefined {
    return doc.variables.find((v) => v.name === name);
}

/**
 * Set a variable (by name) and write it into its linked props. The value is
 * clamped to the variable's bounds / enabled options. Returns the ids of the
 * nodes that changed; re-evaluate the document to see the result.
 */
export function setVariable(doc: TextureDocument, name: string, value: VariableValue): string[] {
    const variable = getVariable(doc, name);
    if (!variable) throw new Error(`No variable named "${name}"`);
    variable.value = clampValue(variable, value);
    return applyVariable(variable, doc.nodes);
}

/** Put every variable back to the value it had in the file. */
export function resetVariables(doc: TextureDocument): string[] {
    doc.activePreset = null;
    const changed = new Set<string>();
    for (const variable of doc.variables) {
        variable.value = clampValue(variable, variable.defaultValue);
        for (const id of applyVariable(variable, doc.nodes)) changed.add(id);
    }
    return [...changed];
}
