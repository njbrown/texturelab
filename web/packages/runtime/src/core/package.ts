/**
 * The .tlab project package (spec Part A): a flat zip with a manifest, texture
 * graphs and content-addressed assets. Mirrors the desktop reader
 * (src/texturelab/package/tlab.cpp) check for check; desktop/web parity CI
 * renders the same packages with both.
 *
 * Everything in a package is untrusted. Limits are applied from the central
 * directory before anything is inflated, and again to what inflates.
 */
import { unzip, type UnzipFileInfo } from "fflate";

import { parseTexture, TextureParseError, type ParseOptions, type TextureDocument } from "./document.js";
import { isObject } from "./json.js";
import { isValidLibraryName, loadShaderTexture, SHADER_INSTANCE_TYPE, ShaderInstanceNode, type ShaderLibrary, type ShaderTexture } from "./shader.js";
import { GraphInstanceNode, GraphTextures, interfaceFromGraph, parseInterface, type GraphTexture } from "./graphinstance.js";

export const PACKAGE_MIME_TYPE = "application/vnd.texturelab.project+zip";
export const PACKAGE_FORMAT = "texturelab.project";
export const PACKAGE_FORMAT_VERSION = 1;

/**
 * Format features this runtime can read (spec §A4.1). textureInstances is
 * the `@texture` node, using a shader texture or a graph texture.
 */
export const KNOWN_FEATURES: readonly string[] = ["customShaders", "textureInstances", "multiOutput", "graphInputs", "shaderLibraries", "assetModels", "hdrAssets"];

const KNOWN_LIBRARY_VERSIONS = new Set(["v1", "v2", "v3", "v4"]);
const MAX_IMAGE_SIDE = 16384;

export interface PackageLimits {
    maxEntries: number;
    maxEntryBytes: number;
    maxTotalBytes: number;
    /** Uncompressed : compressed, for entries over 1 MiB. */
    maxRatio: number;
}

export const DEFAULT_PACKAGE_LIMITS: PackageLimits = {
    maxEntries: 10000,
    maxEntryBytes: 512 * 2 ** 20,
    maxTotalBytes: 2048 * 2 ** 20,
    maxRatio: 200,
};

export interface ProjectParseOptions extends ParseOptions {
    limits?: Partial<PackageLimits>;
}

export interface PackageAsset {
    id: string;
    mime: string;
    bytes: Uint8Array;
    /** A blob: URL for the bytes; revoked by dispose(). */
    url: string;
}

export interface TextureProject {
    /** The entry texture, ready for createRuntime().evaluate(). */
    document: TextureDocument;
    textureId: string;
    name: string;
    /** Ids of the other graph textures in the file (used through `@texture` nodes). */
    otherTextures: string[];
    /** The file's shader textures, by id. */
    shaders: Map<string, ShaderTexture>;
    /**
     * The entry texture runs custom shader code. A gallery shows its
     * thumbnail behind a "Run" gate instead of evaluating it (spec §B6).
     */
    usesCustomShaders: boolean;
    /** thumbnail.png from the package, as a blob: URL ("" if none). */
    thumbnailUrl: string;
    /**
     * The gallery cover: a scene's saved render (`<sceneId>.render.png`,
     * spec §C8), the active scene's if it has one, else the first scene's
     * that does. A blob: URL, "" if none; fall back to thumbnailUrl.
     */
    coverUrl: string;
    assets: Map<string, PackageAsset>;
    manifest: Record<string, unknown>;
    /** Revoke the assets' blob URLs once the document is no longer rendered. */
    dispose(): void;
}

/** "PK\x03\x04": a .tlab package. Legacy .texture files are JSON. */
export function isPackage(data: ArrayBuffer | Uint8Array): boolean {
    const b = data instanceof Uint8Array ? data : new Uint8Array(data);
    return b.length >= 4 && b[0] === 0x50 && b[1] === 0x4b && b[2] === 0x03 && b[3] === 0x04;
}

/** One segment of [A-Za-z0-9._-], not starting with "." (spec §A3, flat). */
export function isSafeEntryName(name: string): boolean {
    return name.length > 0 && name.length <= 255 && !name.startsWith(".") && /^[A-Za-z0-9._-]+$/.test(name);
}

function damaged(detail: string): TextureParseError {
    return new TextureParseError(`This file is damaged or isn't a TextureLab file (${detail})`);
}

function newer(detail: string): TextureParseError {
    return new TextureParseError(`This file needs a newer version of TextureLab (${detail})`);
}

interface Listed {
    name: string;
    compression: number;
    originalSize: number;
}

function unzipChecked(bytes: Uint8Array, limits: PackageLimits): Promise<{ listed: Listed[]; files: Record<string, Uint8Array> }> {
    return new Promise((resolve, reject) => {
        // fflate calls filter for every central-directory entry, in order,
        // before inflating anything; refusing here means a bomb never inflates.
        const listed: Listed[] = [];
        const seen = new Set<string>();
        let total = 0;
        let problem: TextureParseError | null = null;
        const filter = (file: UnzipFileInfo): boolean => {
            if (problem) return false;
            if (listed.length >= limits.maxEntries) problem = damaged("too many entries");
            else if (!isSafeEntryName(file.name)) problem = damaged("bad entry name");
            else if (seen.has(file.name)) problem = damaged("duplicate entry name");
            else if (file.originalSize > limits.maxEntryBytes || total + file.originalSize > limits.maxTotalBytes)
                problem = damaged("too large");
            else if (file.size > 0 && file.originalSize / file.size > limits.maxRatio && file.originalSize > 2 ** 20)
                problem = damaged("compression ratio too high");
            else if (file.compression !== 0 && file.compression !== 8) problem = damaged("unsupported compression");
            if (problem) return false;
            seen.add(file.name);
            total += file.originalSize;
            listed.push({ name: file.name, compression: file.compression, originalSize: file.originalSize });
            return true;
        };
        try {
            unzip(bytes, { filter }, (err, files) => {
                if (problem) return reject(problem);
                if (err) return reject(damaged(err.message || "corrupt"));
                for (const l of listed) {
                    // The directory can lie about sizes.
                    if (!files[l.name] || files[l.name]!.length !== l.originalSize) return reject(damaged("size mismatch"));
                }
                resolve({ listed, files });
            });
        } catch (e) {
            reject(damaged((e as Error).message || "not a zip"));
        }
    });
}

const decoder = new TextDecoder();

function parseJsonEntry(bytes: Uint8Array | undefined, what: string): Record<string, unknown> {
    if (!bytes) throw damaged(`missing ${what}`);
    let json: unknown;
    try {
        json = JSON.parse(decoder.decode(bytes));
    } catch {
        throw damaged(`unreadable ${what}`);
    }
    if (!isObject(json)) throw damaged(`unreadable ${what}`);
    return json;
}

/** "glTF", version 2, and a length the bytes have (spec §A3). */
export function isGlb(b: Uint8Array): boolean {
    if (b.length < 20 || b[0] !== 0x67 || b[1] !== 0x6c || b[2] !== 0x54 || b[3] !== 0x46) return false;
    const view = new DataView(b.buffer, b.byteOffset, b.byteLength);
    const length = view.getUint32(8, true);
    return view.getUint32(4, true) === 2 && length >= 20 && length <= b.length;
}

/** A Radiance .hdr header. */
export function isRadiance(b: Uint8Array): boolean {
    const head = new TextDecoder("latin1").decode(b.subarray(0, 10));
    return head.startsWith("#?RADIANCE") || head.startsWith("#?RGBE");
}

export function sniffImageMime(b: Uint8Array): string {
    if (b.length >= 8 && b[0] === 0x89 && b[1] === 0x50 && b[2] === 0x4e && b[3] === 0x47) return "image/png";
    if (b.length >= 3 && b[0] === 0xff && b[1] === 0xd8 && b[2] === 0xff) return "image/jpeg";
    if (b.length >= 12 && decoder.decode(b.subarray(0, 4)) === "RIFF" && decoder.decode(b.subarray(8, 12)) === "WEBP")
        return "image/webp";
    return "";
}

/** Width and height from the header, without decoding; null if unreadable. */
export function imageSize(b: Uint8Array, mime: string): { width: number; height: number } | null {
    const view = new DataView(b.buffer, b.byteOffset, b.byteLength);
    if (mime === "image/png") {
        if (b.length < 24) return null;
        return { width: view.getUint32(16), height: view.getUint32(20) };
    }
    if (mime === "image/jpeg") {
        // Walk the markers to the first SOFn.
        let i = 2;
        while (i + 9 < b.length) {
            if (b[i] !== 0xff) return null;
            const marker = b[i + 1]!;
            const len = view.getUint16(i + 2);
            const isSof = marker >= 0xc0 && marker <= 0xcf && marker !== 0xc4 && marker !== 0xc8 && marker !== 0xcc;
            if (isSof) return { height: view.getUint16(i + 5), width: view.getUint16(i + 7) };
            i += 2 + len;
        }
        return null;
    }
    if (mime === "image/webp") {
        if (b.length < 30) return null;
        const chunk = decoder.decode(b.subarray(12, 16));
        if (chunk === "VP8X") return { width: 1 + (view.getUint32(24, true) & 0xffffff), height: 1 + (view.getUint32(27, true) & 0xffffff) };
        if (chunk === "VP8 ") return { width: view.getUint16(26, true) & 0x3fff, height: view.getUint16(28, true) & 0x3fff };
        if (chunk === "VP8L") {
            const bits = view.getUint32(21, true);
            return { width: 1 + (bits & 0x3fff), height: 1 + ((bits >> 14) & 0x3fff) };
        }
        return null;
    }
    return null;
}

async function sha256Hex(bytes: Uint8Array): Promise<string> {
    const digest = await globalThis.crypto.subtle.digest("SHA-256", bytes as Uint8Array<ArrayBuffer>);
    return [...new Uint8Array(digest)].map((x) => x.toString(16).padStart(2, "0")).join("");
}

function mapAssetRefs(value: unknown, urls: Map<string, string>): unknown {
    if (typeof value === "string") {
        if (!value.startsWith("asset:sha256:")) return value;
        return urls.get(value.slice(6)) ?? "";
    }
    if (Array.isArray(value)) return value.map((v) => mapAssetRefs(v, urls));
    if (isObject(value)) {
        const out: Record<string, unknown> = {};
        for (const [k, v] of Object.entries(value)) out[k] = mapAssetRefs(v, urls);
        return out;
    }
    return value;
}

/**
 * Parse a .tlab package and its entry texture. Throws TextureParseError for a
 * damaged file, or one that needs a newer TextureLab (unknown
 * requiredFeatures, formatVersion or library version) — never a partial load.
 */
/**
 * The bytes of the cover render: only under a scene's own flat name and only
 * a readable PNG. A bad one is skipped (scenes are optional), never fatal.
 */
function sceneCover(manifest: Record<string, unknown>, files: Record<string, Uint8Array>): Uint8Array | null {
    const scenes = Array.isArray(manifest.scenes) ? manifest.scenes.filter(isObject) : [];
    const active = scenes.findIndex((sc) => sc.id === manifest.activeScene);
    if (active > 0) scenes.unshift(...scenes.splice(active, 1));
    for (const sc of scenes) {
        if (typeof sc.id !== "string" || sc.render !== `${sc.id}.render.png` || !isSafeEntryName(sc.render)) continue;
        const data = files[sc.render];
        if (!data || sniffImageMime(data) !== "image/png") continue;
        const size = imageSize(data, "image/png");
        if (!size || size.width < 1 || size.height < 1 || size.width > MAX_IMAGE_SIDE || size.height > MAX_IMAGE_SIDE) continue;
        return data;
    }
    return null;
}

export async function parseProject(data: ArrayBuffer | Uint8Array, options: ProjectParseOptions = {}): Promise<TextureProject> {
    const bytes = data instanceof Uint8Array ? data : new Uint8Array(data);
    if (!isPackage(bytes)) throw damaged("not a zip");
    const limits = { ...DEFAULT_PACKAGE_LIMITS, ...options.limits };
    const { listed, files } = await unzipChecked(bytes, limits);

    // mimetype first and stored.
    const first = listed[0];
    if (!first || first.name !== "mimetype" || first.compression !== 0 || decoder.decode(files.mimetype) !== PACKAGE_MIME_TYPE)
        throw damaged("not a TextureLab project package");

    const manifest = parseJsonEntry(files["manifest.json"], "manifest");
    if (manifest.format !== PACKAGE_FORMAT) throw damaged("unknown format");
    const formatVersion = typeof manifest.formatVersion === "number" ? manifest.formatVersion : 0;
    if (formatVersion < 1) throw damaged("no format version");
    if (formatVersion > PACKAGE_FORMAT_VERSION) throw newer(`format version ${formatVersion}`);

    const required = Array.isArray(manifest.requiredFeatures) ? manifest.requiredFeatures : [];
    const unknown = required.map((f) => (typeof f === "string" && f ? f : "?")).filter((f) => !KNOWN_FEATURES.includes(f));
    if (unknown.length) throw newer(`features: ${unknown.join(", ")}`);

    const maxLib = typeof manifest.maxLibraryVersion === "string" ? manifest.maxLibraryVersion : "";
    if (maxLib && !KNOWN_LIBRARY_VERSIONS.has(maxLib)) throw newer(`node library ${maxLib}`);

    const textures = Array.isArray(manifest.textures) ? manifest.textures.filter(isObject) : [];
    if (!textures.length) throw damaged("no textures");
    const seenIds = new Set<string>();
    const shaderEntries: Record<string, unknown>[] = [];
    for (const t of textures) {
        const id = typeof t.id === "string" ? t.id : "";
        // As the desktop (tlab.cpp isValidTextureId): ids name flat entries.
        if (!/^[A-Za-z0-9_-]{1,64}$/.test(id) || seenIds.has(id)) throw damaged("bad texture id");
        seenIds.add(id);
        const path = typeof t.path === "string" ? t.path : "";
        const kind = typeof t.kind === "string" ? t.kind : "";
        if (kind === "shader") {
            // shader.json and the code, both required (spec §B3.2).
            const code = typeof t.code === "string" ? t.code : "";
            if (!isSafeEntryName(path) || !files[path] || !isSafeEntryName(code) || !files[code])
                throw damaged(`missing shader ${path}`);
            shaderEntries.push(t);
            continue;
        }
        if (kind && kind !== "graph") throw newer(`${kind} textures`);
        if (!isSafeEntryName(path) || !files[path]) throw damaged(`missing texture ${path}`);
    }
    // Shared shader libraries (§B3.4): shaders compile against them.
    const libraries: ShaderLibrary[] = [];
    for (const l of Array.isArray(manifest.shaderLibraries) ? manifest.shaderLibraries.filter(isObject) : []) {
        const name = typeof l.name === "string" ? l.name : "";
        const path = typeof l.path === "string" ? l.path : "";
        if (!isValidLibraryName(name) || libraries.some((x) => x.name === name) || path !== `${name}.lib.glsl`)
            throw damaged(`bad shader library ${name}`);
        if (!files[path]) throw damaged(`missing shader library ${path}`);
        const includes = Array.isArray(l.includes) ? l.includes.filter((i): i is string => typeof i === "string") : [];
        libraries.push({ name, code: decoder.decode(files[path]), includes });
    }

    // Absent: the first texture. Present, it must name one (as the desktop).
    let entryId = "entryTexture" in manifest ? String(manifest.entryTexture) : String(textures[0]!.id ?? "");
    let entry = textures.find((t) => t.id === entryId);
    if (!entry) throw damaged("the entry texture is missing");
    if (entry.kind === "shader") {
        // What opens has to be a graph.
        entry = textures.find((t) => t.kind !== "shader");
        if (!entry) throw damaged("no graph textures");
        entryId = String(entry.id);
    }
    const graph = parseJsonEntry(files[String(entry.path)], `texture ${String(entry.path)}`);

    // Assets: verified, then exposed as blob URLs.
    const assets = new Map<string, PackageAsset>();
    let thumbnailUrl = "";
    let coverUrl = "";
    const dispose = () => {
        for (const a of assets.values()) URL.revokeObjectURL(a.url);
        if (thumbnailUrl) URL.revokeObjectURL(thumbnailUrl);
        if (coverUrl) URL.revokeObjectURL(coverUrl);
    };
    try {
        for (const a of Array.isArray(manifest.assets) ? manifest.assets.filter(isObject) : []) {
            const id = typeof a.id === "string" ? a.id : "";
            const path = typeof a.path === "string" ? a.path : "";
            const kind = typeof a.kind === "string" ? a.kind : "";
            const mime = typeof a.mime === "string" ? a.mime : "";
            if (kind !== "image" && kind !== "model" && kind !== "environment") throw newer(`${kind} assets`);
            const data = isSafeEntryName(path) ? files[path] : undefined;
            if (!data) throw damaged(`missing asset ${path}`);
            if (`sha256:${await sha256Hex(data)}` !== id) throw damaged(`asset ${path} doesn't match its hash`);
            if (kind !== "image") {
                // Models and HDRs are for scenes (spec §A10 phase 5): checked
                // and kept, not decoded. Textures never use them.
                const ok = kind === "model" ? mime === "model/gltf-binary" && isGlb(data) : mime === "image/vnd.radiance" && isRadiance(data);
                if (!ok) throw damaged(`asset ${path} isn't a ${mime}`);
                const url = URL.createObjectURL(new Blob([data as Uint8Array<ArrayBuffer>], { type: mime }));
                assets.set(id, { id, mime, bytes: data, url });
                continue;
            }
            if (sniffImageMime(data) !== mime) throw damaged(`asset ${path} isn't a ${mime}`);
            const size = imageSize(data, mime);
            if (!size || size.width < 1 || size.height < 1) throw damaged(`asset ${path}: the image can't be read`);
            if (size.width > MAX_IMAGE_SIDE || size.height > MAX_IMAGE_SIDE)
                throw damaged(`asset ${path}: the image is larger than ${MAX_IMAGE_SIDE}×${MAX_IMAGE_SIDE}`);
            const url = URL.createObjectURL(new Blob([data as Uint8Array<ArrayBuffer>], { type: mime }));
            assets.set(id, { id, mime, bytes: data, url });
        }

        // The graph in the shape parseTexture reads: asset refs -> blob URLs,
        // the manifest's export settings, the default output port dropped.
        const urls = new Map([...assets.values()].map((a) => [a.id, a.url] as const));
        const json = mapAssetRefs(graph, urls) as Record<string, unknown>;
        delete json.id;
        delete json.name;
        if (isObject(manifest.export)) json.export = manifest.export;

        const shaders = new Map<string, ShaderTexture>();
        for (const t of shaderEntries) {
            const id = String(t.id);
            const definition = mapAssetRefs(parseJsonEntry(files[String(t.path)], `shader ${String(t.path)}`), urls);
            const name = typeof t.name === "string" ? t.name : id;
            shaders.set(id, loadShaderTexture(id, name, definition, decoder.decode(files[String(t.code)]), libraries));
        }

        // Graph textures, for the `@texture` nodes using them (phase 4w):
        // in the same shape as the entry.
        const graphEntries = new Map<string, GraphTexture>();
        for (const t of textures) {
            if (t.kind === "shader") continue;
            const id = String(t.id);
            const raw = id === entryId ? graph : parseJsonEntry(files[String(t.path)], `texture ${String(t.path)}`);
            const g = mapAssetRefs(raw, urls) as Record<string, unknown>;
            graphEntries.set(id, {
                id,
                name: typeof t.name === "string" ? t.name : id,
                json: g,
                iface: isObject(g.interface) ? parseInterface(g.interface) : interfaceFromGraph(g),
            });
        }
        const graphs = new GraphTextures(graphEntries, (g, o) => parseTexture(g, o));

        const document = parseTexture(json, { ...options, shaders, graphs, graphStack: [entryId] });
        const thumb = files["thumbnail.png"];
        if (thumb && sniffImageMime(thumb) === "image/png")
            thumbnailUrl = URL.createObjectURL(new Blob([thumb as Uint8Array<ArrayBuffer>], { type: "image/png" }));
        const cover = sceneCover(manifest, files);
        if (cover) coverUrl = URL.createObjectURL(new Blob([cover as Uint8Array<ArrayBuffer>], { type: "image/png" }));
        return {
            document,
            textureId: entryId,
            name: typeof entry.name === "string" ? entry.name : typeof graph.name === "string" ? graph.name : "",
            otherTextures: textures.filter((t) => t.kind !== "shader").map((t) => String(t.id)).filter((id) => id !== entryId),
            shaders,
            usesCustomShaders: usesShaders(document, shaders, graphEntries),
            thumbnailUrl,
            coverUrl,
            assets,
            manifest,
            dispose,
        };
    } catch (e) {
        dispose();
        throw e;
    }
}

/** The texture, or a graph texture it uses (at any depth), runs custom shader code. */
function usesShaders(doc: TextureDocument, shaders: ReadonlyMap<string, ShaderTexture>, graphs: ReadonlyMap<string, GraphTexture>): boolean {
    const seen = new Set<string>();
    const refs = (json: Record<string, unknown>) =>
        (Array.isArray(json.nodes) ? json.nodes : [])
            .filter(isObject)
            .filter((n) => n.typeName === SHADER_INSTANCE_TYPE && isObject(n.ref) && typeof n.ref.texture === "string")
            .map((n) => String((n.ref as Record<string, unknown>).texture));
    const visit = (ids: string[]): boolean =>
        ids.some((id) => {
            if (shaders.has(id)) return true;
            const g = graphs.get(id);
            if (!g || seen.has(id)) return false;
            seen.add(id);
            return visit(refs(g.json));
        });
    return [...doc.nodes.values()].some((n) => n instanceof ShaderInstanceNode) ||
        visit([...doc.nodes.values()].filter((n) => n instanceof GraphInstanceNode).map((n) => (n as GraphInstanceNode).refTextureId));
}
