// Graph textures used as nodes, without a GPU (spec §A6, phase 4w): binding
// against the child's interface, the expansion the evaluator draws, and the
// refusals (cycles, nesting depth, expansion bombs). The pixels are checked
// against the desktop by the parity job (golden-instances.tlab).
//
//   node --import ./tests/ts-resolve.mjs tests/instances.ts

import { readFileSync } from "node:fs";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";

import { parseTexture, type ParseOptions, type TextureDocument } from "../packages/runtime/src/core/document.ts";
import {
    flattenInstances,
    GraphInstanceNode,
    GraphTextures,
    interfaceFromGraph,
    MAX_EXPANDED_NODES,
    MAX_NESTING_DEPTH,
    type GraphTexture,
} from "../packages/runtime/src/core/graphinstance.ts";
import { parseProject } from "../packages/runtime/src/core/package.ts";
import { setVariable } from "../packages/runtime/src/core/document.ts";

const here = dirname(fileURLToPath(import.meta.url));
const fixtures = resolve(here, "../../tests/fixtures/tlab");

let failures = 0;
const check = (ok: boolean, what: string, detail = "") => {
    if (ok) return;
    failures++;
    console.error(`FAIL ${what}${detail ? `\n${detail}` : ""}`);
};

const instance = (doc: TextureDocument, id: string) => doc.nodes.get(id) as GraphInstanceNode;

// --- the golden file --------------------------------------------------------
{
    const bytes = readFileSync(resolve(fixtures, "golden-instances.tlab"));
    const project = await parseProject(new Uint8Array(bytes));
    const doc = project.document;
    const a = instance(doc, "n_a"),
        b = instance(doc, "n_b"),
        c = instance(doc, "n_c");
    check(a instanceof GraphInstanceNode && !a.problem, "n_a binds", String(a?.problem));
    check(a.title === "Cells", "an instance is titled after its texture", a.title);
    check(JSON.stringify(a.inputs) === '["i_mask"]', "inputs are the graph inputs", JSON.stringify(a.inputs));
    check(JSON.stringify(a.outputs) === '["o_color","o_cells"]', "outputs top to bottom", JSON.stringify(a.outputs));
    check(JSON.stringify([...a.props.keys()]) === '["v_scale","v_colors","v_level","v_flip","v_mode"]',
        "props are the exposed variables", JSON.stringify([...a.props.keys()]));
    check(a.getProp("v_mode")?.getValue() === 4, "enum override", String(a.getProp("v_mode")?.getValue()));
    check(a.getProp("v_flip")?.getValue() === true, "bool override");
    check(a.getProp("v_scale")?.getValue() === 12, "float override");
    check(b.getProp("v_scale")?.getValue() === 5, "a host variable drives an instance parameter",
        String(b.getProp("v_scale")?.getValue()));
    check(b.getProp("v_mode")?.getValue() === 0, "no override: the texture's value");
    check(c.randomSeed === 1, "seed offset");
    check(!project.usesCustomShaders, "no shaders anywhere");

    const flat = flattenInstances(doc, doc.graphs);
    check(!flat.nodes.has("n_a") && flat.nodes.has("n_a/c_cell"), "instances expand in place");
    check(!flat.nodes.has("n_a/i_mask"), "a wired graph input is replaced by its source");
    check(flat.nodes.has("n_b/i_mask"), "an unwired graph input renders on its own");
    check(flat.connections.some((x) => x.leftNodeId === "n_check" && x.rightNodeId === "n_a/c_thr"),
        "the host's source feeds the graph input's readers");
    check(flat.nodes.has("n_c/t_cells/c_cell"), "nested instances expand too");
    check(flat.connections.some((x) => x.leftNodeId === "n_c/t_bricks" && x.rightNodeId === "n_c/t_cells/c_thr"),
        "a nested graph input reads its host's node");
    check(flat.nodes.get("n_b/c_cell")?.randomSeed === 5 + 2, "inner seed: offset + its own",
        String(flat.nodes.get("n_b/c_cell")?.randomSeed));
    check(flat.nodes.get("n_c/t_cells/c_cell")?.randomSeed === 1 + 3 + 2, "nested seed: both offsets + its own",
        String(flat.nodes.get("n_c/t_cells/c_cell")?.randomSeed));
    check(flat.randomSeed === doc.randomSeed, "the host's seed");
    check(flat.textureChannels.albedo?.node === "n_a/o_color", "a channel on an instance port",
        JSON.stringify(flat.textureChannels.albedo));
    check(flat.textureChannels.normal?.node === "n_b/o_color", '"output" is the first output',
        JSON.stringify(flat.textureChannels.normal));
    check(flat.connections.some((x) => x.leftNodeId === "n_c/o_bricks" && x.rightNodeId === "n_invert"),
        "an instance's output feeds a library node");
    check(flat.nodes.get("n_a/c_thr")?.getProp("invert")?.getValue() === true, "overrides reach the inner props");
    check(flat.nodes.get("n_a/c_blend")?.getProp("opacity")?.getValue() === 0.8, "hidden variables keep their value");
    check(flat.nodes.get("n_c/t_bricks")?.getProp("rows")?.getValue() === 9, "an override of the outer texture");
    check(flat.nodes.get("n_c/t_cells/c_cell")?.getProp("scale")?.getValue() === 20, "an override inside it");

    // Each evaluation starts from fresh copies, and sees variable edits.
    setVariable(doc, "cell_scale", 9);
    const again = flattenInstances(doc, doc.graphs);
    check(again.nodes.get("n_b/c_cell")?.getProp("scale")?.getValue() === 9, "host variable edits reach the copy");
    check(again.nodes.get("n_b/c_cell")?.randomSeed === 7, "seeds don't accumulate across evaluations");
    project.dispose();
}

// --- refusals -----------------------------------------------------------------
function graphJson(nodes: object[], connections: object[] = []): Record<string, unknown> {
    return { libraryVersion: "v3", nodes, connections, variables: [] };
}
const output = (id: string) => ({ typeName: "output", id, properties: {} });
const use = (id: string, texture: string) => ({ typeName: "@texture", id, ref: { texture }, overrides: {} });
const plain = (id: string) => ({ typeName: "color", id, properties: {} });

function library(textures: Record<string, Record<string, unknown>>): GraphTextures {
    const map = new Map<string, GraphTexture>();
    for (const [id, json] of Object.entries(textures)) map.set(id, { id, name: id, json, iface: interfaceFromGraph(json) });
    return new GraphTextures(map, (json, options) => parseTexture(json, options));
}
function load(graphs: GraphTextures, id: string): TextureDocument {
    const options: ParseOptions = { graphs, graphStack: [id] };
    return parseTexture(graphs.get(id)!.json, options);
}

{
    // A uses B, B uses A.
    const graphs = library({
        A: graphJson([use("a_b", "B"), output("a_out")], [{ leftNodeId: "a_b", rightNodeId: "a_out", rightNodeInput: "image" }]),
        B: graphJson([use("b_a", "A"), output("b_out")], [{ leftNodeId: "b_a", rightNodeId: "b_out", rightNodeInput: "image" }]),
    });
    const a = load(graphs, "A");
    const template = graphs.template("B", instance(a, "a_b").options);
    const inner = instance(template, "b_a");
    check(!instance(a, "a_b").problem, "the outer use binds");
    check(!!inner.problem?.includes("cycle"), "a texture using itself is refused", String(inner.problem));
    const flat = flattenInstances(a, graphs);
    check(flat.nodes.has("a_b/b_a"), "the refused node stays, rendering black");
}
{
    // A chain deeper than the limit.
    const textures: Record<string, Record<string, unknown>> = { T0: graphJson([plain("p"), output("o")]) };
    for (let i = 1; i <= MAX_NESTING_DEPTH + 1; i++) textures[`T${i}`] = graphJson([use("u", `T${i - 1}`), output("o")]);
    const graphs = library(textures);
    const top = load(graphs, `T${MAX_NESTING_DEPTH + 1}`);
    let problem: string | null = null;
    let doc: TextureDocument = top;
    for (let depth = 0; depth <= MAX_NESTING_DEPTH && !problem; depth++) {
        const node = instance(doc, "u");
        problem = node.problem;
        if (!problem) doc = graphs.template(node.refTextureId, node.options);
    }
    check(!!problem?.includes("nested"), "nesting is capped", String(problem));
}
{
    // 10 nodes used 10 times, 10 times over: 1000 is fine; 10x more isn't.
    const nodes = Array.from({ length: 10 }, (_, i) => plain(`p${i}`));
    const fanout = (child: string) => graphJson([...Array.from({ length: 10 }, (_, i) => use(`u${i}`, child)), output("o")]);
    const graphs = library({ L0: graphJson([...nodes, output("o")]), L1: fanout("L0"), L2: fanout("L1"), L3: fanout("L2") });
    const host = graphJson([use("ok", "L2"), use("bomb", "L3"), output("o")]);
    const doc = parseTexture(host, { graphs, graphStack: ["host"] });
    const flat = flattenInstances(doc, graphs);
    check(!instance(doc, "ok").problem, "an expansion under the limit runs", String(instance(doc, "ok").problem));
    check(!!instance(doc, "bomb").problem?.includes(String(MAX_EXPANDED_NODES)), "an expansion bomb is refused",
        String(instance(doc, "bomb").problem));
    check(flat.nodes.has("bomb") && !flat.nodes.has("bomb/u0"), "the bomb isn't expanded");
}

// Library versions: v4 (0.5.0) parses; a newer one is refused rather than
// rendered without the nodes it doesn't know.
{
    const v4 = parseTexture({ libraryVersion: "v4", nodes: [], connections: [] });
    check(v4.libraryVersion === "v4", "a v4 texture parses as v4", String(v4.libraryVersion));
    const plain = parseTexture({ nodes: [], connections: [] });
    check(plain.libraryVersion === "v3", "an unversioned texture is v3 at the latest", String(plain.libraryVersion));
    let refused = "";
    try {
        parseTexture({ libraryVersion: "v5", nodes: [], connections: [] });
    } catch (e) {
        refused = String((e as Error).message);
    }
    check(refused.includes("newer version") && refused.includes("v5"), "a v5 texture is refused", refused);
}

if (failures) {
    console.error(`${failures} failure(s)`);
    process.exit(1);
}
console.log("instances: ok");
