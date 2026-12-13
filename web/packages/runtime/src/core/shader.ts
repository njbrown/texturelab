// Shader textures (spec Part B): the shader.json interface, the uniform
// declarations generated from it, a light lint for code the browser is about
// to compile, and the `@texture` node that renders one.
//
// Mirrors src/texturelab/shadertexture.cpp (ShaderDefinition, validate,
// declarations) and src/texturelab/shaderinstancenode.cpp. The declaration
// generator's output is checked against the desktop's from a shared fixture
// corpus (tests/fixtures/shaders).

import { isObject } from "./json.js";
import { TextureNode } from "./node.js";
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

export const SHADER_INSTANCE_TYPE = "@texture";

/** WebGL2 baseline (spec §B3.7), the same numbers as the desktop. */
export const SHADER_LIMITS = { uniformVectors: 200, samplers: 15, outputs: 4 } as const;

export interface ShaderPort {
    id: string;
    name: string;
    label: string;
    kind: string;
}

export interface ShaderParam {
    id: string;
    name: string;
    label: string;
    group: string;
    /** "" when the file names a type this runtime doesn't know. */
    type: PropType | "";
    default: unknown;
    min?: number;
    max?: number;
    step?: number;
    options: string[];
}

export interface ShaderDefinition {
    version: number;
    inputs: ShaderPort[];
    params: ShaderParam[];
    outputs: ShaderPort[];
    clampOutput: boolean;
    includes: string[];
}

export interface ShaderProblem {
    severity: "error" | "warning";
    /** 1-based line in the shader's own code; 0 for the definition. */
    line: number;
    message: string;
    /** The interface item the problem is about, if any. */
    itemId?: string;
    /** The shader library the problem is in (§B3.4), if any. */
    library?: string;
}

/** A shared shader library (spec §B3.4): `<name>.lib.glsl`. */
export interface ShaderLibrary {
    name: string;
    code: string;
    includes: string[];
}

/** A library as compiled into a shader: in dependency order, each once. */
export interface ResolvedInclude {
    name: string;
    code: string;
}

export const MAX_INCLUDE_DEPTH = 8;
export const isValidLibraryName = (name: string): boolean => /^[A-Za-z0-9_-]{1,64}$/.test(name);

/**
 * The libraries `includes` pulls in, dependencies first, each once
 * (shadersource::resolveIncludes). Unknown names, cycles and nesting deeper
 * than MAX_INCLUDE_DEPTH are reported and skipped.
 */
export function resolveIncludes(includes: string[], libraries: ShaderLibrary[]): { resolved: ResolvedInclude[]; problems: ShaderProblem[] } {
    const resolved: ResolvedInclude[] = [];
    const problems: ShaderProblem[] = [];
    const done = new Set<string>();
    const stack: string[] = [];
    const report = (message: string, library: string) => {
        if (!problems.some((p) => p.message === message && (p.library ?? "") === library))
            problems.push({ severity: "error", line: 0, message, ...(library ? { library } : {}) });
    };
    const visit = (name: string, from: string): void => {
        if (done.has(name)) return;
        if (stack.includes(name)) {
            report(`Libraries include each other: ${[...stack.slice(stack.indexOf(name)), name].join(" → ")}.`, from);
            return;
        }
        if (stack.length >= MAX_INCLUDE_DEPTH) {
            report(`Includes nest more than ${MAX_INCLUDE_DEPTH} deep (${[...stack, name].join(" → ")}).`, from);
            return;
        }
        const lib = libraries.find((l) => l.name === name);
        if (!lib) {
            report(`There's no shader library "${name}" in this file.`, from);
            return;
        }
        stack.push(name);
        for (const inner of lib.includes) visit(inner, name);
        stack.pop();
        done.add(name);
        resolved.push({ name: lib.name, code: lib.code });
    };
    for (const name of includes) visit(name, "");
    return { resolved, problems };
}

const PARAM_TYPES: readonly PropType[] = ["float", "int", "bool", "color", "enum", "string", "gradient", "image", "curve"];

const str = (v: unknown, fallback = ""): string => (typeof v === "string" ? v : fallback);
const num = (v: unknown): number | undefined => (typeof v === "number" && Number.isFinite(v) ? v : undefined);

function portFromJson(obj: Record<string, unknown>): ShaderPort {
    return { id: str(obj.id), name: str(obj.name), label: str(obj.label), kind: str(obj.kind, "color") };
}

function paramFromJson(obj: Record<string, unknown>): ShaderParam {
    const type = str(obj.type) as PropType;
    return {
        id: str(obj.id),
        name: str(obj.name),
        label: str(obj.label),
        group: str(obj.group),
        type: PARAM_TYPES.includes(type) ? type : "",
        default: obj.default ?? null,
        min: num(obj.min),
        max: num(obj.max),
        step: num(obj.step),
        options: Array.isArray(obj.options) ? obj.options.map((o) => String(o)) : [],
    };
}

/**
 * Read a shader.json object. Never throws: what's wrong is reported by
 * validateShaderDefinition, as the desktop does.
 */
export function parseShaderDefinition(json: unknown): { definition: ShaderDefinition; problems: ShaderProblem[] } {
    const problems: ShaderProblem[] = [];
    const obj = isObject(json) ? json : {};
    if (!isObject(json)) problems.push({ severity: "error", line: 0, message: "The shader interface isn't an object." });
    const list = (key: string, what: string) => {
        const out: Record<string, unknown>[] = [];
        for (const v of Array.isArray(obj[key]) ? (obj[key] as unknown[]) : []) {
            if (isObject(v)) out.push(v);
            else problems.push({ severity: "error", line: 0, message: `${what} isn't an object.` });
        }
        return out;
    };
    const definition: ShaderDefinition = {
        version: typeof obj.version === "number" ? Math.trunc(obj.version) : 1,
        inputs: list("inputs", "An input").map(portFromJson),
        params: list("params", "A parameter").map(paramFromJson),
        outputs: list("outputs", "An output").map(portFromJson),
        clampOutput: typeof obj.clampOutput === "boolean" ? obj.clampOutput : true,
        includes: Array.isArray(obj.includes) ? obj.includes.map((i) => String(i)) : [],
    };
    return { definition, problems };
}

const RESERVED = new Set(
    (
        // What the generated code declares.
        "uv process main fragColor v_texCoord initRandom Gradient Curve randomFloat randomVec2 randomVec3 " +
        "sampleGradient evalCurve " +
        // GLSL ES 3.00 keywords and types.
        "attribute const uniform varying layout centroid flat smooth break continue do for while switch case " +
        "default if else in out inout float int void bool true false invariant discard return mat2 mat3 mat4 " +
        "vec2 vec3 vec4 ivec2 ivec3 ivec4 bvec2 bvec3 bvec4 uint uvec2 uvec3 uvec4 sampler2D sampler3D " +
        "samplerCube struct lowp mediump highp precision texture input output filter sample common partition " +
        "active asm class union enum typedef template this goto inline noinline volatile public static extern " +
        "external interface long short double half fixed unsigned superp sizeof cast namespace using patch " +
        "subroutine resource"
    ).split(" "),
);

export function isValidShaderIdentifier(name: string): boolean {
    return /^[A-Za-z][A-Za-z0-9_]*$/.test(name) && !name.includes("__") && !name.startsWith("gl_");
}

export function isReservedShaderName(name: string): boolean {
    return name.startsWith("_") || RESERVED.has(name);
}

export function displayLabel(item: { name: string; label: string }): string {
    return item.label || item.name;
}

/** Uniform vectors the interface costs (spec §B3.7). */
export function shaderUniformVectors(def: ShaderDefinition): number {
    let n = def.inputs.length; // bool <in>_connected each
    for (const p of def.params) {
        if (p.type === "gradient") n += 65;
        else if (p.type === "curve") n += 97;
        else if (p.type && p.type !== "image" && p.type !== "string") n += 1;
    }
    return n;
}

export function shaderSamplers(def: ShaderDefinition): number {
    return def.inputs.length + def.params.filter((p) => p.type === "image").length;
}

/** The interface's rules: the same checks and messages as the desktop's ShaderDefinition::validate. */
export function validateShaderDefinition(def: ShaderDefinition): ShaderProblem[] {
    const problems: ShaderProblem[] = [];
    const error = (itemId: string, message: string) => problems.push({ severity: "error", line: 0, message, itemId });
    const ids = new Set<string>();
    const glslNames = new Set<string>();
    const check = (id: string, name: string, glslName: string, what: string) => {
        if (!id) error(id, `${/^[io]/.test(what) ? "An" : "A"} ${what} has no id.`);
        else if (ids.has(id)) error(id, `Two items share the id "${id}".`);
        ids.add(id);
        if (what === "output" || what === "parameter") {
            // out_<name> and prop_<name> in code: only the identifier rules.
            if (!isValidShaderIdentifier(name)) error(id, `"${name}" isn't a valid name.`);
            else if (glslNames.has(glslName)) error(id, `The name "${name}" is used twice.`);
            glslNames.add(glslName);
            return;
        }
        if (!isValidShaderIdentifier(name))
            error(id, `"${name}" isn't a valid name: use letters, digits and _, starting with a letter.`);
        else if (isReservedShaderName(name)) error(id, `"${name}" is reserved.`);
        else if (glslNames.has(glslName)) error(id, `The name "${name}" is used twice.`);
        glslNames.add(glslName);
    };

    for (const input of def.inputs) {
        check(input.id, input.name, input.name, "input");
        glslNames.add(`${input.name}_connected`);
        if (input.kind !== "color" && input.kind !== "grayscale") error(input.id, `Input "${input.name}" has an unknown kind.`);
    }
    for (const p of def.params) {
        check(p.id, p.name, `prop_${p.name}`, "parameter");
        if (!p.type) {
            error(p.id, `Parameter "${p.name}" has an unknown type.`);
            continue;
        }
        if (p.type === "float" || p.type === "int") {
            if (p.min !== undefined && p.max !== undefined && p.min > p.max) error(p.id, `Parameter "${p.name}": min is above max.`);
            const d = num(p.default);
            if (d !== undefined && ((p.min !== undefined && d < p.min) || (p.max !== undefined && d > p.max)))
                error(p.id, `Parameter "${p.name}": the default is outside min and max.`);
        }
        if (p.type === "enum" && !p.options.length) error(p.id, `Parameter "${p.name}" has no options.`);
    }
    for (const out of def.outputs) check(out.id, out.name, `out_${out.name}`, "output");

    if (def.outputs.length < 1 || def.outputs.length > SHADER_LIMITS.outputs) error("", `A shader has 1 to ${SHADER_LIMITS.outputs} outputs.`);
    const samplers = shaderSamplers(def);
    if (samplers > SHADER_LIMITS.samplers)
        error("", `Inputs and image parameters use ${samplers} texture units; the limit is ${SHADER_LIMITS.samplers}.`);
    const vectors = shaderUniformVectors(def);
    if (vectors > SHADER_LIMITS.uniformVectors)
        error("", `Parameters use ${vectors} uniform vectors; the limit is ${SHADER_LIMITS.uniformVectors}.`);
    return problems;
}

const UNIFORM_TYPES: Partial<Record<PropType, string>> = {
    int: "int",
    float: "float",
    bool: "bool",
    enum: "int",
    color: "vec4",
    gradient: "Gradient",
    image: "sampler2D",
    curve: "Curve",
};

/**
 * The uniforms user code sees: `<input>` and `<input>_connected` for each
 * input, then `prop_<name>` for each parameter. Byte-identical to the
 * desktop's ShaderDefinition::declarations().
 */
export function shaderDeclarations(def: ShaderDefinition): string {
    let code = "";
    for (const input of def.inputs) {
        code += `uniform sampler2D ${input.name};\n`;
        code += `uniform bool ${input.name}_connected;\n`;
    }
    for (const p of def.params) {
        const type = p.type ? UNIFORM_TYPES[p.type] : undefined;
        if (type) code += `uniform ${type} prop_${p.name};\n`;
    }
    return code + "\n";
}

/** Blank out comments, keeping every newline so line numbers hold. */
function stripComments(code: string): string {
    return code.replace(/\/\*[\s\S]*?\*\/|\/\/[^\n]*/g, (m) => m.replace(/[^\n]/g, " "));
}

/**
 * Cheap checks for code the browser is about to compile (spec §B6). The
 * desktop validates with glslang as GLSL ES 3.00 and 1.50; the browser's
 * compiler only knows ES, so this catches what would work in one and not the
 * other, and loops that can hang the GPU.
 */
export function lintShaderCode(code: string, outputs = 1): ShaderProblem[] {
    const problems: ShaderProblem[] = [];
    const lines = stripComments(code).split("\n");
    const rules: { re: RegExp; severity: "error" | "warning"; message: string }[] = [
        { re: /^\s*#\s*version\b/, severity: "error", message: "Don't write #version: the header is generated." },
        { re: /^\s*#\s*extension\b/, severity: "error", message: "Extensions aren't available: shaders stay within WebGL2." },
        { re: /\btexture(2D|Cube)\s*\(/, severity: "error", message: "Use texture() instead of texture2D()." },
        { re: /\b(double|dvec[234]|dmat[234])\b/, severity: "error", message: "double isn't available in WebGL2." },
        { re: /\bgl_FragColor\b/, severity: "error", message: "Return the color from process() instead of writing gl_FragColor." },
        { re: /\bwhile\s*\(\s*(true|1)\s*\)/, severity: "warning", message: "This loop has no end condition: it can hang the GPU." },
        { re: /\bfor\s*\([^;]*;\s*;/, severity: "warning", message: "This loop has no end condition: it can hang the GPU." },
    ];
    lines.forEach((text, i) => {
        for (const rule of rules) if (rule.re.test(text)) problems.push({ severity: rule.severity, line: i + 1, message: rule.message });
    });
    // One output: process() returns it. Several: it writes out_<name> (§B3.6).
    const type = outputs > 1 ? "void" : "vec4";
    if (!new RegExp(`\\b${type}\\s+process\\s*\\(\\s*vec2\\s+\\w+\\s*\\)\\s*\\{`).test(lines.join("\n")))
        problems.push({ severity: "error", line: 0, message: `The code needs a ${type} process(vec2 uv) function.` });
    return problems;
}

/** A shader texture from a package: its interface and code. */
export interface ShaderTexture {
    id: string;
    name: string;
    definition: ShaderDefinition;
    code: string;
    /** Definition and lint problems; a texture with errors renders black. */
    problems: ShaderProblem[];
    /** The libraries `definition.includes` pulls in, resolved. */
    includes: ResolvedInclude[];
}

export function loadShaderTexture(id: string, name: string, definitionJson: unknown, code: string, libraries: ShaderLibrary[] = []): ShaderTexture {
    const { definition, problems } = parseShaderDefinition(definitionJson);
    const { resolved, problems: includeProblems } = resolveIncludes(definition.includes, libraries);
    problems.push(...validateShaderDefinition(definition), ...includeProblems, ...lintShaderCode(code, definition.outputs.length));
    return { id, name, definition, code, problems, includes: resolved };
}

function createProp(param: ShaderParam): AnyProp | null {
    let prop: AnyProp;
    switch (param.type) {
        case "float":
            prop = new FloatProp();
            prop.value = param.min ?? 0;
            break;
        case "int":
            prop = new IntProp();
            prop.value = param.min !== undefined ? Math.trunc(param.min) : 0;
            break;
        case "bool":
            prop = new BoolProp();
            break;
        case "color":
            prop = new ColorProp();
            prop.value = { r: 1, g: 1, b: 1, a: 1 };
            break;
        case "enum":
            prop = new EnumProp();
            break;
        case "string":
            prop = new StringProp();
            break;
        case "gradient":
            prop = new GradientProp();
            break;
        case "image":
            prop = new ImageProp();
            break;
        case "curve":
            prop = new CurveProp();
            break;
        default:
            return null;
    }
    prop.name = param.id;
    applyParam(param, prop);
    if (param.default !== null && param.default !== undefined) prop.fromJsonValue(param.default);
    applyParam(param, prop); // clamp the default into range
    return prop;
}

/** Ranges, options and label from the interface; clamps the value. */
function applyParam(param: ShaderParam, prop: AnyProp): void {
    prop.displayName = displayLabel(param);
    if (prop instanceof FloatProp) {
        prop.minValue = param.min ?? 0;
        prop.maxValue = param.max ?? 1;
        prop.step = param.step ?? 0.01;
        if (param.min !== undefined && prop.value < prop.minValue) prop.value = prop.minValue;
        if (param.max !== undefined && prop.value > prop.maxValue) prop.value = prop.maxValue;
    } else if (prop instanceof IntProp) {
        prop.minValue = param.min !== undefined ? Math.trunc(param.min) : 0;
        prop.maxValue = param.max !== undefined ? Math.trunc(param.max) : 100;
        prop.step = param.step !== undefined ? Math.max(1, Math.trunc(param.step)) : 1;
        if (param.min !== undefined && prop.value < prop.minValue) prop.value = prop.minValue;
        if (param.max !== undefined && prop.value > prop.maxValue) prop.value = prop.maxValue;
    } else if (prop instanceof EnumProp) {
        prop.values = [...param.options];
        if (prop.index >= param.options.length) prop.index = Math.max(0, param.options.length - 1);
        if (prop.index < 0) prop.index = 0;
    }
}

/**
 * The `@texture` node (spec §B3.2): ports and props come from the shader's
 * interface, keyed by its stable ids; the uniforms use the names. Overrides
 * for parameters the shader no longer has (or has with another type) are
 * ignored, as on desktop.
 */
export class ShaderInstanceNode extends TextureNode {
    refTextureId = "";
    shader: ShaderTexture | null = null;
    /** Off when the viewer chose not to run custom shaders (the gallery gate). */
    blocked = false;
    private readonly inputNames = new Map<string, string>();
    private readonly propNames = new Map<string, string>();

    constructor() {
        super();
        this.typeName = SHADER_INSTANCE_TYPE;
        this.title = "Missing Shader";
    }

    override get unsupportedReason(): string | null {
        if (!this.shader) return "the shader texture it uses is missing";
        if (this.blocked) return "custom shaders are not running";
        const error = this.shader.problems.find((p) => p.severity === "error");
        if (error) return `the shader has an error: ${error.message}${error.line ? ` (line ${error.line})` : ""}`;
        return null;
    }

    override inputUniformName(port: string): string {
        return this.inputNames.get(port) ?? port;
    }

    override propUniformName(key: string): string {
        return this.propNames.get(key) ?? key;
    }

    override uniformDeclarations(): string {
        return this.shader ? shaderDeclarations(this.shader.definition) : super.uniformDeclarations();
    }

    override multiOutputNames(): string[] | null {
        const outs = this.shader?.definition.outputs ?? [];
        return outs.length > 1 ? outs.map((o) => o.name) : null;
    }

    override includeSource(): string {
        return (this.shader?.includes ?? []).map((i) => (i.code.endsWith("\n") ? i.code : i.code + "\n")).join("");
    }

    /** Build the ports and props from `shader`, applying the saved overrides. */
    bind(shader: ShaderTexture | null, overrides: Record<string, unknown>): void {
        this.shader = shader;
        this.inputs = [];
        this.props.clear();
        this.propertyGroups = [];
        this.inputNames.clear();
        this.propNames.clear();
        if (!shader) return;

        const def = shader.definition;
        this.title = shader.name;
        this.shaderSource = shader.code;
        this.clampOutput = def.clampOutput;
        // Output ports are the shader's output ids, in location order.
        this.outputs = def.outputs.map((o) => o.id);
        for (const input of def.inputs) {
            this.inputs.push(input.id);
            this.inputNames.set(input.id, input.name);
        }
        let order = 0;
        for (const param of def.params) {
            const prop = createProp(param);
            if (!prop) continue;
            const o = overrides[param.id];
            if (isObject(o) && o.type === param.type) {
                prop.fromJsonValue(o.value);
                applyParam(param, prop);
            }
            prop.order = order++;
            this.props.set(param.id, prop);
            this.propNames.set(param.id, param.name);
            if (param.group) {
                let group = this.propertyGroups.find((g) => g.name === param.group);
                if (!group) {
                    group = new PropertyGroup();
                    group.name = param.group;
                    group.collapsed = false;
                    this.propertyGroups.push(group);
                }
                group.add(prop);
            }
        }
    }
}
