// Shader textures without a GPU: the shared fixture corpus
// (tests/fixtures/shaders, also checked by the desktop's tst_shadertexture),
// the ES lint, and the `@texture` node's props and overrides.
//
//   node --import ./tests/ts-resolve.mjs tests/shaders.ts

import { readdirSync, readFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

import {
    lintShaderCode,
    loadShaderTexture,
    parseShaderDefinition,
    resolveIncludes,
    shaderDeclarations,
    ShaderInstanceNode,
    validateShaderDefinition,
} from "../packages/runtime/src/core/shader.ts";
import { parseTexture } from "../packages/runtime/src/core/document.ts";
import { assembleFragmentShader } from "../packages/runtime/src/core/gl/program.ts";
import { GraphInputNode } from "../packages/runtime/src/core/graphinput.ts";
import { KNOWN_FEATURES } from "../packages/runtime/src/core/package.ts";

const here = dirname(fileURLToPath(import.meta.url));
const fixtures = resolve(here, "../../tests/fixtures/shaders");

let failures = 0;
const check = (ok: boolean, what: string, detail = "") => {
    if (ok) return;
    failures++;
    console.log(`FAIL ${what}${detail ? `\n${detail}` : ""}`);
};

// Fixtures: the same declarations and problems as the desktop.
const files = readdirSync(fixtures).filter((f) => f.endsWith(".shader.json")).sort();
check(files.length >= 4, "fixture corpus is there");
for (const file of files) {
    const base = join(fixtures, file.slice(0, -".shader.json".length));
    const { definition, problems } = parseShaderDefinition(JSON.parse(readFileSync(join(fixtures, file), "utf8")));
    problems.push(...validateShaderDefinition(definition));
    const decl = shaderDeclarations(definition);
    const expectedDecl = readFileSync(`${base}.decl.glsl`, "utf8");
    check(decl === expectedDecl, `${file}: declarations`, `--- web\n${decl}--- desktop\n${expectedDecl}`);
    const messages = problems.map((p) => (p.itemId ? `${p.itemId}: ` : "") + p.message);
    const probs = messages.length ? messages.join("\n") + "\n" : "";
    const expectedProbs = readFileSync(`${base}.problems.txt`, "utf8");
    check(probs === expectedProbs, `${file}: problems`, `--- web\n${probs}--- desktop\n${expectedProbs}`);
}

// Lint: lines are the code's own, comments don't count.
const lint = (code: string) => lintShaderCode(code).map((p) => `${p.severity}@${p.line}: ${p.message}`);
const ok = "vec4 process(vec2 uv)\n{\n    return vec4(uv, 0.0, 1.0); // texture2D( in a comment\n}\n";
check(lint(ok).length === 0, "clean code has no lint", lint(ok).join("\n"));
const bad = "#version 330\nvec4 process(vec2 uv)\n{\n    double d = 1.0;\n    while (true) {}\n    return texture2D(image, uv);\n}\n";
const got = lint(bad);
check(got.some((l) => l.startsWith("error@1:")), "#version is an error on line 1", got.join("\n"));
check(got.some((l) => l.startsWith("error@4:")), "double is an error on line 4", got.join("\n"));
check(got.some((l) => l.startsWith("warning@5:")), "while(true) warns on line 5", got.join("\n"));
check(got.some((l) => l.startsWith("error@6:")), "texture2D is an error on line 6", got.join("\n"));
check(lint("void main() {}").some((l) => l.includes("process(")), "missing process() is an error");
check(lint("vec4 process(vec2 uv) { for (;;) {} return vec4(1.0); }").some((l) => l.startsWith("warning@1")), "for(;;) warns");

// The node: props keyed by id, uniforms by name, overrides by type.
const def = JSON.parse(readFileSync(join(fixtures, "every-type.shader.json"), "utf8"));
const shader = loadShaderTexture("tex_1", "Every Type", def, "vec4 process(vec2 uv) { return vec4(prop_amount); }");
check(!shader.problems.length, "every-type loads clean", JSON.stringify(shader.problems));
const node = new ShaderInstanceNode();
node.bind(shader, {
    p_000001: { type: "float", value: 0.75 },
    p_000002: { type: "float", value: 9 }, // wrong type: ignored
    p_000005: { type: "enum", value: 1 },
    gone: { type: "float", value: 1 },
});
check(node.unsupportedReason === null, "bound node renders", String(node.unsupportedReason));
check(node.title === "Every Type", "title is the shader's name");
check(node.inputs.join() === "in_a1b2c3,in_d4e5f6", "ports are the input ids", node.inputs.join());
check(node.inputUniformName("in_d4e5f6") === "mask", "port uniform is the input name");
check(node.propUniformName("p_000010") === "precision", "prop uniform is the param name");
check(node.getProp("p_000001")?.getValue() === 0.75, "float override applies");
check(node.getProp("p_000002")?.getValue() === 3, "override of another type is ignored");
check(node.getProp("p_000005")?.getValue() === 1, "enum override applies");
check(node.uniformDeclarations() === readFileSync(join(fixtures, "every-type.decl.glsl"), "utf8"), "node declares the fixture's uniforms");
const tint = node.getProp("p_000004")?.getValue() as { r: number; g: number; b: number };
check(Math.abs(tint.r - 1) < 1e-6 && Math.abs(tint.g - 128 / 255) < 1e-6, "color default", JSON.stringify(tint));

const clamped = new ShaderInstanceNode();
clamped.bind(shader, { p_000001: { type: "float", value: 7 } });
check(clamped.getProp("p_000001")?.getValue() === 1, "overrides clamp into range");

const missing = new ShaderInstanceNode();
missing.bind(null, {});
check(!!missing.unsupportedReason?.includes("missing"), "unbound node reports the missing shader");
node.blocked = true;
check(!!node.unsupportedReason?.includes("not running"), "blocked node doesn't run");

const broken = loadShaderTexture("tex_2", "Broken", def, "vec4 process(vec2 uv) { return texture2D(image, uv); }");
const brokenNode = new ShaderInstanceNode();
brokenNode.bind(broken, {});
check(!!brokenNode.unsupportedReason?.includes("line 1"), "lint errors stop the node with the line", String(brokenNode.unsupportedReason));

// Graph format, spec A-3b: named outputs, channel ports, graph inputs.
{
    const doc = parseTexture({
        libraryVersion: "v3",
        nodes: [
            { id: "in", typeName: "@graphinput", properties: { name: "mask", kind: "normal", useFallback: false } },
            { id: "blend", typeName: "blend", properties: {} },
        ],
        connections: [
            { leftNodeId: "in", rightNodeId: "blend", rightNodeInput: "colorA" },
            { leftNodeId: "in", leftNodeOutput: "alt", rightNodeId: "blend", rightNodeInput: "colorB" },
        ],
        editor: { textureChannels: { albedo: "blend", normal: { node: "in", port: "output" }, height: { node: "in", port: "alt" } } },
    });
    const input = doc.nodes.get("in");
    check(input instanceof GraphInputNode, "@graphinput loads as a graph input");
    check((input as GraphInputNode).kind === "normal", "graph input kind is read by name", (input as GraphInputNode)?.kind);
    check((input as GraphInputNode).portName === "mask", "graph input name");
    check(doc.connections.map((c) => c.leftNodeOutput).join() === "output,alt", "connections keep their output", JSON.stringify(doc.connections));
    check(doc.textureChannels.albedo?.node === "blend" && doc.textureChannels.albedo.port === "output", "legacy channel is the first output");
    check(doc.textureChannels.height?.port === "alt", "channel keeps its port");
    check(KNOWN_FEATURES.includes("multiOutput") && KNOWN_FEATURES.includes("graphInputs"), "A-3b features are known");
}

// Shared shader libraries, spec §B3.4: dependency order, once each, and the
// same problems as the desktop.
{
    const libs = [
        { name: "a", code: "float a() { return b() + c(); }", includes: ["b", "c"] },
        { name: "b", code: "float b() { return c(); }", includes: ["c"] },
        { name: "c", code: "float c() { return 1.0; }", includes: [] },
    ];
    const order = resolveIncludes(["a", "c"], libs);
    check(order.resolved.map((r) => r.name).join() === "c,b,a" && !order.problems.length, "includes resolve dependencies first", JSON.stringify(order));
    const loop = resolveIncludes(["x"], [{ name: "x", code: "", includes: ["y"] }, { name: "y", code: "", includes: ["x"] }]);
    check(loop.problems.length === 1 && loop.problems[0]!.message.includes("x → y → x") && loop.problems[0]!.library === "y", "include cycles are reported", JSON.stringify(loop.problems));
    check(resolveIncludes(["nope"], []).problems[0]?.message === 'There\'s no shader library "nope" in this file.', "unknown includes are reported");

    const withLib = loadShaderTexture("tex_3", "Uses A", { ...def, includes: ["a"] }, "vec4 process(vec2 uv) { return vec4(a()); }", libs);
    check(withLib.includes.map((i) => i.name).join() === "c,b,a", "a shader texture resolves its includes");
    const node = new ShaderInstanceNode();
    node.bind(withLib, {});
    const src = assembleFragmentShader(node).source;
    check(src.indexOf("float c()") < src.indexOf("float a()") && src.indexOf("float a()") < src.indexOf("uniform float prop_amount"), "library code goes before the declarations");
    check(KNOWN_FEATURES.includes("shaderLibraries"), "shaderLibraries is a known feature");
}

console.log(failures ? `${failures} failed` : "shaders: all passed");
process.exit(failures ? 1 : 0);
