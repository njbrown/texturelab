#!/usr/bin/env python3
"""Writes infinite-loop.tlab: a graph whose shader never finishes. It must
never run unasked: the web gallery gates it (web/tests/smoke.ts --shaders),
and it stays out of tests/fixtures/tlab so the parity job doesn't render it.

    python3 tests/fixtures/shaders/make-infinite-loop.py out.tlab [thumbnail.png]
    build/src/texturelab/texturelab-render out.tlab --write-tlab tests/fixtures/shaders/infinite-loop.tlab
"""
import json
import sys
import zipfile

definition = {
    "version": 1,
    "inputs": [],
    "params": [{"id": "p_speed", "name": "speed", "label": "Speed", "type": "float", "default": 0.001, "min": 0, "max": 1}],
    "outputs": [{"id": "o_out", "name": "output", "kind": "color"}],
    "clampOutput": True,
    "includes": [],
}
# The break depends on a uniform, so the compiler can't drop the loop; with
# speed >= 0 it never triggers.
code = """vec4 process(vec2 uv)
{
    float v = 0.0;
    while (true) {
        v += prop_speed;
        if (v < 0.0)
            break;
    }
    return vec4(uv, v, 1.0);
}
"""
graph = {
    "appVersion": "0.4.1",
    "libraryVersion": "v3",
    "randomSeed": 0,
    "textureWidth": 256,
    "textureHeight": 256,
    "nodes": [{"typeName": "@texture", "id": "n_hang", "exportName": "", "ref": {"texture": "tex_hang"},
               "seedOffset": 0, "overrides": {}}],
    "connections": [],
    "editor": {"textureChannels": {"albedo": {"node": "n_hang", "port": "output"}}},
    "variables": [],
    "scene": {"nodes": {"n_hang": {"x": 0, "y": 0}}, "frames": [], "comments": []},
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
        {"id": "tex_graph", "name": "Infinite Loop", "path": "tex_graph.graph.json"},
        {"id": "tex_hang", "name": "Never Ends", "kind": "shader", "path": "tex_hang.shader.json", "code": "tex_hang.shader.glsl"},
    ],
    "assets": [],
}
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr(zipfile.ZipInfo("mimetype"), "application/vnd.texturelab.project+zip", compress_type=zipfile.ZIP_STORED)
    deflate = dict(compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("manifest.json", json.dumps(manifest, indent=4), **deflate)
    z.writestr("tex_graph.graph.json", json.dumps(graph, indent=4), **deflate)
    z.writestr("tex_hang.shader.json", json.dumps(definition, indent=4), **deflate)
    z.writestr("tex_hang.shader.glsl", code, **deflate)
    if len(sys.argv) > 2:
        z.write(sys.argv[2], "thumbnail.png", compress_type=zipfile.ZIP_STORED)
