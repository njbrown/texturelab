#!/usr/bin/env python3
"""Writes golden-includes.tlab: two shader textures sharing shader libraries
(spec §B3.4), for the desktop <-> web parity job (scripts/parity.sh).

    python3 tests/fixtures/tlab/make-golden-includes.py out.tlab
    build/src/texturelab/texturelab-render out.tlab --write-tlab tests/fixtures/tlab/golden-includes.tlab

The second step rewrites it with the desktop's own writer, so the fixture is
exactly what the app saves.

It covers: a library including another (shapes -> hash); a shader including
both, so hash goes in once, first; a second shader including only shapes;
libraries listed in the manifest in an order that isn't dependency order.
No per-pixel random, so GPUs agree.
"""
import json
import sys
import zipfile

hash_code = """// Deterministic per-cell values.
float cellHash(vec2 id)
{
    return fract(sin(dot(id, vec2(12.9898, 78.233))) * 43758.5453);
}
"""
shapes_code = """// Soft shapes, centred in a 0-1 cell.
float ring(vec2 p, float radius, float width)
{
    float d = abs(length(p - 0.5) - radius);
    return 1.0 - smoothstep(0.0, width, d);
}

float dots(vec2 uv, float count)
{
    vec2 id = floor(uv * count);
    vec2 cell = fract(uv * count);
    return ring(cell, 0.15 + 0.2 * cellHash(id), 0.06);
}
"""

rings_def = {
    "version": 1,
    "inputs": [],
    "params": [
        {"id": "p_count", "name": "count", "label": "Count", "type": "int", "default": 5, "min": 1, "max": 16},
        {"id": "p_color", "name": "color", "label": "Color", "type": "color",
         "default": {"r": 0.2, "g": 0.55, "b": 0.8, "a": 1}},
    ],
    "outputs": [{"id": "o_out", "name": "output", "label": "Output", "kind": "color"}],
    "clampOutput": True,
    "includes": ["hash", "shapes"],
}
rings_code = """// Rings of random sizes, one per cell, tinted per cell.
vec4 process(vec2 uv)
{
    float n = float(prop_count);
    float shade = 0.6 + 0.4 * cellHash(floor(uv * n) + 7.0);
    return vec4(prop_color.rgb * shade * dots(uv, n), 1.0);
}
"""

halo_def = {
    "version": 1,
    "inputs": [{"id": "i_image", "name": "image", "label": "Image", "kind": "color"}],
    "params": [],
    "outputs": [{"id": "o_out", "name": "output", "label": "Output", "kind": "grayscale"}],
    "clampOutput": True,
    "includes": ["shapes"],
}
halo_code = """// One large ring over the input's brightness.
vec4 process(vec2 uv)
{
    float base = image_connected ? dot(texture(image, uv).rgb, vec3(0.333)) : 0.0;
    return vec4(vec3(max(base, ring(uv, 0.35, 0.05))), 1.0);
}
"""

nodes = [
    {"typeName": "@texture", "id": "n_rings", "exportName": "", "ref": {"texture": "tex_rings"},
     "seedOffset": 0, "overrides": {"p_count": {"type": "int", "value": 7}}},
    {"typeName": "@texture", "id": "n_halo", "exportName": "", "ref": {"texture": "tex_halo"},
     "seedOffset": 0, "overrides": {}},
]
connections = [
    {"leftNodeId": "n_rings", "rightNodeId": "n_halo", "rightNodeInput": "i_image"},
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
        "albedo": {"node": "n_rings", "port": "output"},
        "height": {"node": "n_halo", "port": "output"},
    }},
    "variables": [],
    "scene": {"nodes": {n["id"]: {"x": i * 250, "y": 0} for i, n in enumerate(nodes)}, "frames": [], "comments": []},
}
manifest = {
    "format": "texturelab.project",
    "formatVersion": 1,
    "appVersion": "0.4.1",
    "maxLibraryVersion": "v3",
    "requiredFeatures": ["customShaders", "textureInstances", "shaderLibraries"],
    "entryTexture": "tex_graph",
    "export": {"filePattern": "${project}_${name}", "destination": ""},
    "textures": [
        {"id": "tex_graph", "name": "Golden Includes", "path": "tex_graph.graph.json"},
        {"id": "tex_rings", "name": "Rings", "kind": "shader", "path": "tex_rings.shader.json",
         "code": "tex_rings.shader.glsl"},
        {"id": "tex_halo", "name": "Halo", "kind": "shader", "path": "tex_halo.shader.json",
         "code": "tex_halo.shader.glsl"},
    ],
    # Not in dependency order: shapes includes hash.
    "shaderLibraries": [
        {"name": "shapes", "path": "shapes.lib.glsl", "includes": ["hash"]},
        {"name": "hash", "path": "hash.lib.glsl", "includes": []},
    ],
    "assets": [],
}

with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr(zipfile.ZipInfo("mimetype"), "application/vnd.texturelab.project+zip", compress_type=zipfile.ZIP_STORED)
    deflate = dict(compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("manifest.json", json.dumps(manifest, indent=4), **deflate)
    z.writestr("tex_graph.graph.json", json.dumps(graph, indent=4), **deflate)
    z.writestr("tex_rings.shader.json", json.dumps(rings_def, indent=4), **deflate)
    z.writestr("tex_rings.shader.glsl", rings_code, **deflate)
    z.writestr("tex_halo.shader.json", json.dumps(halo_def, indent=4), **deflate)
    z.writestr("tex_halo.shader.glsl", halo_code, **deflate)
    z.writestr("shapes.lib.glsl", shapes_code, **deflate)
    z.writestr("hash.lib.glsl", hash_code, **deflate)
