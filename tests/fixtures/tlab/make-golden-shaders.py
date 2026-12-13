#!/usr/bin/env python3
"""Writes golden-shaders.tlab: a graph using three shader textures, for the
desktop <-> web parity job (scripts/parity.sh) and the package tests.

    python3 tests/fixtures/tlab/make-golden-shaders.py out.tlab
    build/src/texturelab/texturelab-render out.tlab --write-tlab tests/fixtures/tlab/golden-shaders.tlab

The second step rewrites it with the desktop's own writer, so the fixture is
exactly what the app saves.

It covers: a generator with int, enum, bool and gradient params; a filter
with a color and a grayscale input, an unconnected-input fallback and
overrides; clampOutput off feeding a library node; and shaders on several
channels. No per-pixel random, so GPUs agree.
"""
import json
import sys
import zipfile

rings_def = {
    "version": 1,
    "inputs": [],
    "params": [
        {"id": "p_scale", "name": "scale", "label": "Scale", "type": "float", "default": 6, "min": 1, "max": 20, "step": 0.1},
        {"id": "p_steps", "name": "steps", "label": "Steps", "type": "int", "default": 8, "min": 2, "max": 32},
        {"id": "p_mode", "name": "mode", "label": "Mode", "type": "enum", "options": ["Sine", "Saw"]},
        {"id": "p_flip", "name": "flip", "label": "Flip", "type": "bool", "default": False},
        {"id": "p_ramp", "name": "ramp", "label": "Ramp", "type": "gradient", "default": {
            "points": [
                {"color": {"r": 0.1, "g": 0.05, "b": 0.3, "a": 1}, "position": 0},
                {"color": {"r": 0.9, "g": 0.5, "b": 0.2, "a": 1}, "position": 0.6},
                {"color": {"r": 1, "g": 1, "b": 0.85, "a": 1}, "position": 1}]}},
    ],
    "outputs": [{"id": "o_out", "name": "output", "kind": "color"}],
    "clampOutput": True,
    "includes": [],
}
rings_code = """// Concentric rings through a gradient.
vec4 process(vec2 uv)
{
    float d = length(uv - vec2(0.5)) * prop_scale;
    float v = prop_mode == 0 ? 0.5 + 0.5 * sin(d * 6.2831853) : fract(d);
    if (prop_flip)
        v = 1.0 - v;
    float n = float(prop_steps);
    v = floor(v * n) / (n - 1.0);
    return vec4(sampleGradient(prop_ramp, clamp(v, 0.0, 1.0)), 1.0);
}
"""

tint_def = {
    "version": 1,
    "inputs": [
        {"id": "i_image", "name": "image", "label": "Image", "kind": "color"},
        {"id": "i_mask", "name": "mask", "label": "Mask", "kind": "grayscale"},
    ],
    "params": [
        {"id": "p_tint", "name": "tint", "label": "Tint", "type": "color", "default": {"r": 1, "g": 1, "b": 1, "a": 1}},
        {"id": "p_amount", "name": "amount", "label": "Amount", "type": "float", "default": 0.5, "min": 0, "max": 1},
    ],
    "outputs": [{"id": "o_out", "name": "output", "kind": "color"}],
    "clampOutput": True,
    "includes": [],
}
tint_code = """vec4 process(vec2 uv)
{
    vec4 base = image_connected ? texture(image, uv) : vec4(0.5, 0.5, 0.5, 1.0);
    float m = mask_connected ? texture(mask, uv).r : 1.0;
    return vec4(mix(base.rgb, base.rgb * prop_tint.rgb, prop_amount * m), 1.0);
}
"""

boost_def = {
    "version": 1,
    "inputs": [{"id": "i_in", "name": "src", "label": "Source", "kind": "grayscale"}],
    "params": [{"id": "p_gain", "name": "gain", "label": "Gain", "type": "float", "default": 2.5, "min": 0, "max": 4}],
    "outputs": [{"id": "o_out", "name": "output", "kind": "color"}],
    "clampOutput": False,
    "includes": [],
}
boost_code = """// Unclamped: values go above 1 and the next node sees them.
vec4 process(vec2 uv)
{
    float v = texture(src, uv).r * prop_gain - 0.75;
    return vec4(vec3(v), 1.0);
}
"""


def instance(node_id, ref, overrides=None, seed=0):
    return {"typeName": "@texture", "id": node_id, "exportName": "", "ref": {"texture": ref},
            "seedOffset": seed, "overrides": overrides or {}}


nodes = [
    instance("n_rings", "tex_rings", {"p_scale": {"type": "float", "value": 9},
                                      "p_mode": {"type": "enum", "value": 1}}),
    instance("n_rings2", "tex_rings", {"p_flip": {"type": "bool", "value": True},
                                       "p_steps": {"type": "int", "value": 4}}),
    {"typeName": "checkerboard", "id": "n_check", "exportName": "", "randomSeed": 0, "properties": {}},
    instance("n_tint", "tex_tint", {"p_tint": {"type": "color", "value": {"r": 0.2, "g": 0.6, "b": 1, "a": 1}},
                                    "p_amount": {"type": "float", "value": 0.8}}),
    # Image unconnected (gray fallback); the mask is Boost's unclamped
    # output, so amount * mask goes past what a clamped mask could give.
    instance("n_tint_free", "tex_tint", {"p_tint": {"type": "color", "value": {"r": 1, "g": 0.2, "b": 0.1, "a": 1}},
                                         "p_amount": {"type": "float", "value": 0.3}}),
    instance("n_boost", "tex_boost"),
    {"typeName": "invert", "id": "n_invert", "exportName": "", "randomSeed": 0, "properties": {}},
    {"typeName": "normalmap", "id": "n_normal", "exportName": "", "randomSeed": 0, "properties": {}},
]
connections = [
    {"leftNodeId": "n_rings", "rightNodeId": "n_tint", "rightNodeInput": "i_image"},
    {"leftNodeId": "n_check", "rightNodeId": "n_tint", "rightNodeInput": "i_mask"},
    {"leftNodeId": "n_rings2", "rightNodeId": "n_boost", "rightNodeInput": "i_in"},
    {"leftNodeId": "n_boost", "rightNodeId": "n_invert", "rightNodeInput": "color"},
    {"leftNodeId": "n_boost", "rightNodeId": "n_tint_free", "rightNodeInput": "i_mask"},
    {"leftNodeId": "n_rings2", "rightNodeId": "n_normal", "rightNodeInput": "height"},
]
graph = {
    "appVersion": "0.4.1",
    "libraryVersion": "v3",
    "randomSeed": 0,
    "textureWidth": 1024,
    "textureHeight": 1024,
    "nodes": nodes,
    "connections": connections,
    "editor": {"textureChannels": {
        "albedo": {"node": "n_tint", "port": "output"},
        "roughness": {"node": "n_invert", "port": "output"},
        "normal": {"node": "n_normal", "port": "output"},
        "height": {"node": "n_rings2", "port": "output"},
        "ao": {"node": "n_tint_free", "port": "output"},
    }},
    "variables": [],
    "scene": {"nodes": {n["id"]: {"x": i * 200, "y": 0} for i, n in enumerate(nodes)}, "frames": [], "comments": []},
}
manifest = {
    "format": "texturelab.project",
    "formatVersion": 1,
    "appVersion": "0.4.1",
    "maxLibraryVersion": "v3",
    "requiredFeatures": ["customShaders", "textureInstances"],
    "entryTexture": "tex_graph",
    "export": {"filePattern": "${project}_${name}", "destination": ""},
    "textures": [
        {"id": "tex_graph", "name": "Golden Shaders", "path": "tex_graph.graph.json"},
        {"id": "tex_rings", "name": "Rings", "kind": "shader", "path": "tex_rings.shader.json", "code": "tex_rings.shader.glsl"},
        {"id": "tex_tint", "name": "Tint Mix", "kind": "shader", "path": "tex_tint.shader.json", "code": "tex_tint.shader.glsl"},
        {"id": "tex_boost", "name": "Boost", "kind": "shader", "path": "tex_boost.shader.json", "code": "tex_boost.shader.glsl"},
    ],
    "assets": [],
}

with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr(zipfile.ZipInfo("mimetype"), "application/vnd.texturelab.project+zip", compress_type=zipfile.ZIP_STORED)
    deflate = dict(compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("manifest.json", json.dumps(manifest, indent=4), **deflate)
    z.writestr("tex_graph.graph.json", json.dumps(graph, indent=4), **deflate)
    for tid, d, code in [("tex_rings", rings_def, rings_code), ("tex_tint", tint_def, tint_code), ("tex_boost", boost_def, boost_code)]:
        z.writestr(f"{tid}.shader.json", json.dumps(d, indent=4), **deflate)
        z.writestr(f"{tid}.shader.glsl", code, **deflate)
