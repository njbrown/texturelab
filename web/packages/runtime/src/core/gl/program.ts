// Shader assembly (mirrors TextureRenderer::buildShaderForNode) and
// compilation with KHR_parallel_shader_compile when available.

import type { TextureNode } from "../node.js";
import { curveLib, fragmentPreamble, gradientLib, randomLib, standardVertexSource } from "./shaderlib.js";

export interface AssembledShader {
    source: string;
    /** Line count before the node's own source, for mapping error lines. */
    prefixLines: number;
}

export function assembleFragmentShader(node: TextureNode): AssembledShader {
    let preamble = fragmentPreamble;
    const outputs = node.multiOutputNames();
    if (outputs) preamble = multiOutputPreamble(preamble, outputs, node.clampOutput);
    else if (!node.clampOutput) preamble = preamble.replace("fragColor = clamp(result, 0.0, 1.0);", "fragColor = result;");
    // As shadersource::assemble: the built-in libraries, the shader's
    // included libraries (§B3.4), then the declarations.
    const prefix = preamble + randomLib + gradientLib + curveLib + "\n" + node.includeSource() + node.uniformDeclarations() + "\n";
    return {
        source: prefix + node.shaderSource,
        prefixLines: prefix.split("\n").length - 1,
    };
}

/** The fragment output a multi-output shader writes at `location`. */
export const fragOutputName = (location: number): string => `_fragOut${location}`;

/**
 * The preamble for a shader with several outputs, as shadersource::assemble
 * makes it: `void process` writes the `out_<name>` globals, and main()
 * copies them (clamped unless told not to) to fragment output i.
 */
export function multiOutputPreamble(preamble: string, names: string[], clamp: boolean): string {
    let outs = "";
    let copies = "";
    names.forEach((name, i) => {
        const frag = fragOutputName(i);
        outs += `layout(location = ${i}) out vec4 ${frag};\n`;
        outs += `vec4 out_${name} = vec4(0.0, 0.0, 0.0, 1.0);\n`;
        copies += clamp ? `${frag} = clamp(out_${name}, 0.0, 1.0);\n` : `${frag} = out_${name};\n`;
    });
    return preamble
        .replace("vec4 process(vec2 uv);", "void process(vec2 uv);")
        .replace("out vec4 fragColor;", outs)
        .replace("vec4 result = process(v_texCoord);", "process(v_texCoord);")
        .replace("fragColor = clamp(result, 0.0, 1.0);", copies);
}

export interface Program {
    program: WebGLProgram;
    uniforms: Map<string, WebGLUniformLocation | null>;
}

export class ShaderCompileError extends Error {
    override name = "ShaderCompileError";
}

const PARALLEL_COMPLETION_STATUS = 0x91b1; // COMPLETION_STATUS_KHR

interface Pending {
    vs: WebGLShader;
    fs: WebGLShader;
    program: WebGLProgram;
    shader: AssembledShader;
}

/** Compiles and caches node programs, keyed by full fragment source. */
export class ProgramCache {
    private readonly gl: WebGL2RenderingContext;
    private readonly parallel: boolean;
    private readonly ready = new Map<string, Program | ShaderCompileError>();
    private readonly pending = new Map<string, Pending>();

    constructor(gl: WebGL2RenderingContext) {
        this.gl = gl;
        this.parallel = !!gl.getExtension("KHR_parallel_shader_compile");
    }

    /** Start compiling; doesn't block. */
    request(shader: AssembledShader): void {
        if (this.ready.has(shader.source) || this.pending.has(shader.source)) return;
        const gl = this.gl;
        const vs = gl.createShader(gl.VERTEX_SHADER)!;
        gl.shaderSource(vs, standardVertexSource);
        gl.compileShader(vs);
        const fs = gl.createShader(gl.FRAGMENT_SHADER)!;
        gl.shaderSource(fs, shader.source);
        gl.compileShader(fs);
        const program = gl.createProgram()!;
        gl.attachShader(program, vs);
        gl.attachShader(program, fs);
        // Same attribute slots as the desktop quad (VertexUsage::Position/TexCoord0).
        gl.bindAttribLocation(program, 0, "a_pos");
        gl.bindAttribLocation(program, 2, "a_texCoord");
        gl.linkProgram(program);
        this.pending.set(shader.source, { vs, fs, program, shader });
    }

    /** Resolves once every requested program has finished compiling. */
    async settle(yieldFn: () => Promise<void>): Promise<void> {
        if (this.parallel) {
            while ([...this.pending.values()].some((p) => !this.gl.getProgramParameter(p.program, PARALLEL_COMPLETION_STATUS))) {
                await yieldFn();
            }
        }
        for (const [key, p] of this.pending) this.ready.set(key, this.finish(p));
        this.pending.clear();
    }

    /** Program for an assembled shader (compiling synchronously if needed). */
    get(shader: AssembledShader): Program | ShaderCompileError {
        let result = this.ready.get(shader.source);
        if (!result) {
            this.request(shader);
            const p = this.pending.get(shader.source)!;
            this.pending.delete(shader.source);
            result = this.finish(p);
            this.ready.set(shader.source, result);
        }
        return result;
    }

    private finish(p: Pending): Program | ShaderCompileError {
        const gl = this.gl;
        let error: ShaderCompileError | null = null;
        if (!gl.getProgramParameter(p.program, gl.LINK_STATUS)) {
            const log =
                gl.getShaderInfoLog(p.fs) || gl.getShaderInfoLog(p.vs) || gl.getProgramInfoLog(p.program) || "unknown error";
            error = new ShaderCompileError(remapErrorLines(log, p.shader.prefixLines));
        }
        gl.detachShader(p.program, p.vs);
        gl.detachShader(p.program, p.fs);
        gl.deleteShader(p.vs);
        gl.deleteShader(p.fs);
        if (error) {
            gl.deleteProgram(p.program);
            return error;
        }
        return { program: p.program, uniforms: new Map() };
    }

    dispose(): void {
        for (const p of this.ready.values()) if (!(p instanceof Error)) this.gl.deleteProgram(p.program);
        this.ready.clear();
    }
}

/** Rewrite "ERROR: 0:123:" line numbers to be relative to the node source. */
function remapErrorLines(log: string, prefixLines: number): string {
    return log.replace(/(ERROR|WARNING): (\d+):(\d+):/g, (_m, kind, file, line) => {
        const rel = Number(line) - prefixLines;
        return rel > 0 ? `${kind}: node source line ${rel}:` : `${kind}: ${file}:${line} (prelude):`;
    });
}

export function uniformLocation(gl: WebGL2RenderingContext, p: Program, name: string): WebGLUniformLocation | null {
    let loc = p.uniforms.get(name);
    if (loc === undefined) {
        loc = gl.getUniformLocation(p.program, name);
        p.uniforms.set(name, loc);
    }
    return loc;
}
