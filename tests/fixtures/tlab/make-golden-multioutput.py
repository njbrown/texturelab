#!/usr/bin/env python3
"""Writes golden-multioutput.tlab: a shader texture with four outputs (spec
§B3.6), for the desktop <-> web parity job (scripts/parity.sh), M6's gate.

    python3 tests/fixtures/tlab/make-golden-multioutput.py out.tlab
    build/src/texturelab/texturelab-render out.tlab --write-tlab tests/fixtures/tlab/golden-multioutput.tlab

The second step rewrites it with the desktop's own writer, so the fixture is
exactly what the app saves.

It covers: one pass writing four outputs (albedo, normal, roughness,
height); outputs on four channels; a non-first output feeding a library
node; a channel naming "output", which is the first output; an input and
params feeding all four. No per-pixel random, so GPUs agree.
"""
import json
import sys
import zipfile

tiles_def = {
    "version": 1,
    "inputs": [{"id": "i_grime", "name": "grime", "label": "Grime", "kind": "grayscale"}],
    "params": [
        {"id": "p_count", "name": "count", "label": "Count", "type": "int", "default": 4, "min": 1, "max": 16},
        {"id": "p_gap", "name": "gap", "label": "Gap", "type": "float", "default": 0.06, "min": 0, "max": 0.3},
        {"id": "p_color", "name": "color", "label": "Color", "type": "color",
         "default": {"r": 0.75, "g": 0.35, "b": 0.2, "a": 1}},
    ],
    "outputs": [
        {"id": "o_albedo", "name": "albedo", "label": "Albedo", "kind": "color"},
        {"id": "o_normal", "name": "normal", "label": "Normal", "kind": "color"},
        {"id": "o_rough", "name": "rough", "label": "Roughness", "kind": "grayscale"},
        {"id": "o_height", "name": "height", "label": "Height", "kind": "grayscale"},
    ],
    "clampOutput": True,
    "includes": [],
}
tiles_code = """// Square tiles: four maps from one piece of code.
void process(vec2 uv)
{
    float n = float(prop_count);
    vec2 cell = fract(uv * n);
    vec2 id = floor(uv * n);
    // Distance to the tile's edge, 0 in the gap.
    vec2 e = min(cell, 1.0 - cell);
    float edge = smoothstep(0.0, max(prop_gap, 0.001), min(e.x, e.y));
    float grime = grime_connected ? texture(grime, uv).r : 0.0;
    float shade = 0.8 + 0.2 * fract(sin(dot(id, vec2(12.9898, 78.233))) * 43758.5453);

    out_albedo = vec4(mix(vec3(0.15), prop_color.rgb * shade, edge) * (1.0 - 0.5 * grime), 1.0);
    // Slopes towards the edges, as a tangent-space normal.
    vec2 slope = (cell - 0.5) * (1.0 - edge) * 2.0;
    out_normal = vec4(normalize(vec3(-slope, 1.0)) * 0.5 + 0.5, 1.0);
    out_rough = vec4(vec3(mix(0.9, 0.35, edge) + 0.1 * grime), 1.0);
    out_height = vec4(vec3(edge * shade), 1.0);
}
"""

nodes = [
    {"typeName": "checkerboard", "id": "n_check", "exportName": "", "randomSeed": 0, "properties": {}},
    {"typeName": "@texture", "id": "n_tiles", "exportName": "", "ref": {"texture": "tex_tiles"},
     "seedOffset": 0, "overrides": {"p_count": {"type": "int", "value": 6}}},
    {"typeName": "invert", "id": "n_invert", "exportName": "", "randomSeed": 0, "properties": {}},
]
connections = [
    {"leftNodeId": "n_check", "rightNodeId": "n_tiles", "rightNodeInput": "i_grime"},
    # A non-first output into a library node.
    {"leftNodeId": "n_tiles", "leftNodeOutput": "o_height", "rightNodeId": "n_invert", "rightNodeInput": "color"},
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
        "albedo": {"node": "n_tiles", "port": "o_albedo"},
        "normal": {"node": "n_tiles", "port": "o_normal"},
        "roughness": {"node": "n_tiles", "port": "o_rough"},
        "height": {"node": "n_tiles", "port": "o_height"},
        "ao": {"node": "n_invert", "port": "output"},
        # "output" on a shader instance is its first output.
        "metalness": {"node": "n_tiles", "port": "output"},
    }},
    "variables": [],
    "scene": {"nodes": {n["id"]: {"x": i * 250, "y": 0} for i, n in enumerate(nodes)}, "frames": [], "comments": []},
}
manifest = {
    "format": "texturelab.project",
    "formatVersion": 1,
    "appVersion": "0.4.1",
    "maxLibraryVersion": "v3",
    "requiredFeatures": ["customShaders", "textureInstances", "multiOutput"],
    "entryTexture": "tex_graph",
    "export": {"filePattern": "${project}_${name}", "destination": ""},
    "textures": [
        {"id": "tex_graph", "name": "Golden Multi-Output", "path": "tex_graph.graph.json"},
        {"id": "tex_tiles", "name": "Tile Set", "kind": "shader", "path": "tex_tiles.shader.json",
         "code": "tex_tiles.shader.glsl"},
    ],
    "assets": [],
}

with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr(zipfile.ZipInfo("mimetype"), "application/vnd.texturelab.project+zip", compress_type=zipfile.ZIP_STORED)
    deflate = dict(compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("manifest.json", json.dumps(manifest, indent=4), **deflate)
    z.writestr("tex_graph.graph.json", json.dumps(graph, indent=4), **deflate)
    z.writestr("tex_tiles.shader.json", json.dumps(tiles_def, indent=4), **deflate)
    z.writestr("tex_tiles.shader.glsl", tiles_code, **deflate)
