// The .tlab JSON Schemas (docs/schema/): every JSON entry of every .tlab
// fixture validates against the schema for its suffix, and hand-made bad
// documents are rejected, so the schemas aren't vacuous.
//
// golden-scenes.tlab is the desktop's own writing of a package with two
// scenes (one with a saved render), a GLB model asset and every light type:
// built from golden-instances.tlab with a hand-written scene, then saved with
// `texturelab-render <in.tlab> --write-tlab tests/fixtures/tlab/golden-scenes.tlab`
// so its manifest and scene.json are exactly what PresentationScene::toJson
// and tlab::write produce.
//
//   node --import ./tests/ts-resolve.mjs tests/schema.ts

import { readdirSync, readFileSync, statSync } from "node:fs";
import { dirname, relative, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { unzipSync } from "fflate";
import { Ajv2020 } from "ajv/dist/2020.js";

import { isSafeEntryName } from "../packages/runtime/src/core/package.ts";

const here = dirname(fileURLToPath(import.meta.url));
const repo = resolve(here, "../..");
const fixtures = resolve(repo, "tests/fixtures");
const schemaDir = resolve(repo, "docs/schema");

let failures = 0;
const check = (ok: boolean, what: string, detail = "") => {
    if (ok) return;
    failures++;
    console.error(`FAIL ${what}${detail ? `\n${detail}` : ""}`);
};

// --- the schemas ------------------------------------------------------------

// strictTypes would want a "type" beside every keyword in if/then branches.
const ajv = new Ajv2020({ allErrors: true, strict: true, strictTypes: false });
type Kind = "manifest" | "graph" | "shader" | "scene";
const kinds: Kind[] = ["manifest", "graph", "shader", "scene"];
const validators = new Map(
    kinds.map((k) => {
        const schema = JSON.parse(readFileSync(resolve(schemaDir, `${k}.schema.json`), "utf8"));
        return [k, ajv.compile(schema)] as const;
    }),
);

function errorsOf(kind: Kind, doc: unknown): string {
    const validate = validators.get(kind)!;
    if (validate(doc)) return "";
    return ajv.errorsText(validate.errors, { separator: "\n  " });
}

function kindOf(name: string): Kind | null {
    if (name === "manifest.json") return "manifest";
    if (name.endsWith(".graph.json")) return "graph";
    if (name.endsWith(".shader.json")) return "shader";
    if (name.endsWith(".scene.json")) return "scene";
    return null;
}

// --- every fixture validates ------------------------------------------------

/**
 * Fixture entries known not to validate, and the error expected. When one
 * starts validating (the fixture was fixed), the test fails until it's
 * removed from here.
 */
const KNOWN_INVALID: Record<string, string> = {};

function findPackages(dir: string): string[] {
    return readdirSync(dir).flatMap((name) => {
        const path = resolve(dir, name);
        if (statSync(path).isDirectory()) return findPackages(path);
        return name.endsWith(".tlab") ? [path] : [];
    });
}

const packages = findPackages(fixtures);
check(packages.length > 0, "found .tlab fixtures");
const counts: Record<Kind, number> = { manifest: 0, graph: 0, shader: 0, scene: 0 };
const seenKnown = new Set<string>();
const decoder = new TextDecoder();

for (const path of packages) {
    const file = relative(fixtures, path);
    const entries = unzipSync(new Uint8Array(readFileSync(path)));
    const names = Object.keys(entries);
    check(names[0] === "mimetype", `${file}: mimetype is the first entry`);
    for (const name of names) check(isSafeEntryName(name), `${file}: flat entry name ${name}`);

    for (const name of names) {
        const kind = kindOf(name);
        if (!kind) continue;
        let doc: unknown;
        try {
            doc = JSON.parse(decoder.decode(entries[name]));
        } catch (e) {
            check(false, `${file}:${name} parses`, String(e));
            continue;
        }
        counts[kind]++;
        const key = `${file}:${name}`;
        const errors = errorsOf(kind, doc);
        if (key in KNOWN_INVALID) {
            seenKnown.add(key);
            check(errors.includes(KNOWN_INVALID[key]!), `${key} still has its known problem (remove it from KNOWN_INVALID if fixed)`, errors);
            continue;
        }
        check(!errors, `${key} is a valid ${kind}`, errors && `  ${errors}`);
    }

    // What the schema can't say: names derived from ids, and that the
    // manifest's entries exist.
    const manifest = JSON.parse(decoder.decode(entries["manifest.json"]));
    for (const t of manifest.textures ?? []) {
        const shader = t.kind === "shader";
        check(t.path === `${t.id}${shader ? ".shader.json" : ".graph.json"}` && !!entries[t.path], `${file}: texture ${t.id} at its own name`);
        if (shader) check(t.code === `${t.id}.shader.glsl` && !!entries[t.code], `${file}: shader ${t.id} code at its own name`);
    }
    for (const a of manifest.assets ?? []) check(a.path.startsWith(a.id.slice(7) + ".") && !!entries[a.path], `${file}: asset ${a.id} at its hash`);
    for (const l of manifest.shaderLibraries ?? []) check(!!entries[l.path], `${file}: library ${l.name} present`);
    for (const s of manifest.scenes ?? []) {
        check(s.path === `${s.id}.scene.json` && !!entries[s.path], `${file}: scene ${s.id} at its own name`);
        if (s.render) check(s.render === `${s.id}.render.png` && !!entries[s.render], `${file}: scene ${s.id} render at its own name`);
    }
}
for (const key of Object.keys(KNOWN_INVALID)) check(seenKnown.has(key), `known-invalid fixture entry ${key} still exists`);
for (const kind of kinds) check(counts[kind] > 0, `fixtures cover ${kind}.json`, JSON.stringify(counts));

// The loose shader.json fixtures shared with tst_shadertexture.
for (const name of ["every-type.shader.json", "no-inputs.shader.json"]) {
    const doc = JSON.parse(readFileSync(resolve(fixtures, "shaders", name), "utf8"));
    const errors = errorsOf("shader", doc);
    check(!errors, `shaders/${name} is a valid shader`, errors);
}
check(!!errorsOf("shader", JSON.parse(readFileSync(resolve(fixtures, "shaders/bad-names.shader.json"), "utf8"))), "shaders/bad-names.shader.json is rejected");

// --- bad documents are rejected ---------------------------------------------

const scenes = unzipSync(new Uint8Array(readFileSync(resolve(fixtures, "tlab/golden-scenes.tlab"))));
const json = (name: string) => JSON.parse(decoder.decode(scenes[name])) as Record<string, any>;
const base = {
    manifest: json("manifest.json"),
    graph: json("tex_graph.graph.json"),
    scene: json("scn_studio.scene.json"),
    shader: JSON.parse(readFileSync(resolve(fixtures, "shaders/every-type.shader.json"), "utf8")) as Record<string, any>,
};
for (const kind of kinds) check(!errorsOf(kind, base[kind]), `base ${kind} for the rejections is valid`, errorsOf(kind, base[kind]));

/** A deep copy of the base document of `kind`, changed by `edit`, must not validate. */
function rejects(kind: Kind, what: string, edit: (doc: Record<string, any>) => void) {
    const doc = structuredClone(base[kind]);
    edit(doc);
    check(!!errorsOf(kind, doc), `${kind}: rejects ${what}`);
}

// manifest
rejects("manifest", "another format", (m) => (m.format = "texturelab.other"));
rejects("manifest", "a newer formatVersion", (m) => (m.formatVersion = 2));
rejects("manifest", "a string formatVersion", (m) => (m.formatVersion = "1"));
rejects("manifest", "no textures", (m) => (m.textures = []));
rejects("manifest", "a texture id with /", (m) => (m.textures[0].id = "tex/graph"));
rejects("manifest", "a texture id with \\", (m) => (m.textures[0].id = "tex\\graph"));
rejects("manifest", "a texture path with /", (m) => (m.textures[0].path = "sub/tex_graph.graph.json"));
rejects("manifest", "a graph texture under a shader name", (m) => (m.textures[0].path = "tex_graph.shader.json"));
rejects("manifest", "a shader texture without code", (m) => (m.textures[0] = { id: "tex_s", kind: "shader", path: "tex_s.shader.json" }));
rejects("manifest", "an unknown texture kind", (m) => (m.textures[0].kind = "video"));
rejects("manifest", "an unknown required feature", (m) => m.requiredFeatures.push("timeTravel"));
rejects("manifest", "an unknown library version", (m) => (m.maxLibraryVersion = "v5"));
rejects("manifest", "an asset id that isn't a sha256", (m) => (m.assets[0].id = "sha256:abc"));
rejects("manifest", "an asset path with a folder", (m) => (m.assets[0].path = `../${m.assets[0].path}`));
rejects("manifest", "a model with an image mime", (m) => (m.assets[0].mime = "image/png"));
rejects("manifest", "an unknown asset kind", (m) => (m.assets[0].kind = "audio"));
rejects("manifest", "a string asset size", (m) => (m.assets[0].size = "888"));
rejects("manifest", "an unknown origin", (m) => (m.assets[0].origin = "web"));
rejects("manifest", "a scene id with /", (m) => (m.scenes[0].id = "a/b"));
rejects("manifest", "a scene render outside the flat names", (m) => (m.scenes[0].render = "../cover.png"));
rejects("manifest", "a scene render that isn't a PNG name", (m) => (m.scenes[0].render = "scn_studio.render.jpg"));
rejects("manifest", "a library path that isn't .lib.glsl", (m) => (m.shaderLibraries = [{ name: "hash", path: "hash.glsl" }]));
rejects("manifest", "a non-array optionalFeatures", (m) => (m.optionalFeatures = "presentationScenes"));

// graph
rejects("graph", "no nodes", (g) => delete g.nodes);
rejects("graph", "a resolution that isn't a power of two", (g) => (g.textureWidth = 1000));
rejects("graph", "an unknown library version", (g) => (g.libraryVersion = "v9"));
rejects("graph", "a node without an id", (g) => delete g.nodes[0].id);
rejects("graph", "an unknown format-level node", (g) => (g.nodes[0].typeName = "@video"));
rejects("graph", "an instance ref with /", (g) => (g.nodes.find((n: any) => n.typeName === "@texture").ref.texture = "../tex"));
rejects("graph", "an override of an unknown type", (g) => {
    const n = g.nodes.find((n: any) => n.typeName === "@texture");
    n.overrides.v_x = { type: "vector", value: 1 };
});
rejects("graph", "a float override holding a string", (g) => {
    const n = g.nodes.find((n: any) => n.typeName === "@texture");
    n.overrides.v_x = { type: "float", value: "0.5" };
});
rejects("graph", "a numeric rightNodeInput", (g) => (g.connections[0].rightNodeInput = 3));
rejects("graph", "an unknown channel", (g) => (g.editor.textureChannels.emissive = { node: "n_a", port: "output" }));
rejects("graph", "a string node seed", (g) => (g.nodes.find((n: any) => !n.typeName.startsWith("@")).randomSeed = "4"));

// shader
rejects("shader", "no outputs", (s) => (s.outputs = []));
rejects("shader", "five outputs", (s) => (s.outputs = [1, 2, 3, 4, 5].map((i) => ({ id: `o_${i}`, name: `out${i}` }))));
rejects("shader", "a gl_ name", (s) => (s.inputs[0].name = "gl_thing"));
rejects("shader", "a name with __", (s) => (s.params[0].name = "a__b"));
rejects("shader", "a normal input", (s) => (s.inputs[0].kind = "normal"));
rejects("shader", "an enum without options", (s) => delete s.params.find((p: any) => p.type === "enum").options);
rejects("shader", "an unknown param type", (s) => (s.params[0].type = "vector"));
rejects("shader", "a float default that's a string", (s) => (s.params[0].default = "0.5"));
rejects("shader", "an include with /", (s) => (s.includes = ["lib/hash"]));

// scene
rejects("scene", "an unknown light type", (s) => (s.lights[0].type = "area"));
rejects("scene", "nine lights", (s) => (s.lights = Array(9).fill(s.lights[0])));
rejects("scene", "a shadow map over 2048", (s) => (s.lights[0].shadow.resolution = 4096));
rejects("scene", "a spot cone over 89 degrees", (s) => (s.lights[2].outerAngle = 120));
rejects("scene", "a 2-component colour", (s) => (s.lights[0].color = [1, 1]));
rejects("scene", "a field of view over 120", (s) => (s.camera.cameras[0].fov = 200));
rejects("scene", "no cameras", (s) => (s.camera.cameras = []));
rejects("scene", "an unknown background", (s) => (s.environment.background.mode = "rainbow"));
rejects("scene", "a background colour over 1", (s) => (s.environment.background.color = [2, 0, 0]));
rejects("scene", "an unknown tonemapper", (s) => (s.post.tonemapper = "filmic"));
rejects("scene", "a vignette over 1", (s) => (s.post.vignette = 1.5));
rejects("scene", "a render wider than 4096", (s) => (s.render.width = 8192));
rejects("scene", "a jpeg render format name", (s) => (s.render.format = "jpeg"));
rejects("scene", "a 32-bit render", (s) => (s.render.bitDepth = 32));
rejects("scene", "a mesh path", (s) => (s.objects[0].mesh = "meshes/rock.glb"));
rejects("scene", "a texture id with /", (s) => (s.objects[0].material.texture = "a/b"));
rejects("scene", "an unknown material slot", (s) => (s.objects[0].material.channels.emissive = "albedo"));
rejects("scene", "a floor opacity over 1", (s) => (s.objects.find((o: any) => o.material?.shadowCatcher).material.shadowOpacity = 2));

if (failures) {
    console.error(`${failures} failure(s)`);
    process.exit(1);
}
console.log(`schema: ok (${packages.length} packages: ${kinds.map((k) => `${counts[k]} ${k}`).join(", ")})`);
