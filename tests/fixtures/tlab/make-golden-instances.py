#!/usr/bin/env python3
"""Writes golden-instances.tlab: graph textures used as nodes (spec §A6), for
the desktop <-> web parity job (scripts/parity.sh), M8's gate.

    python3 tests/fixtures/tlab/make-golden-instances.py out.tlab
    build/src/texturelab/texturelab-render out.tlab --write-tlab tests/fixtures/tlab/golden-instances.tlab

The second step rewrites it with the desktop's own writer, so the fixture is
exactly what the app saves (each graph.json gains its "interface").

"Cells" has a graph input, two outputs and exposed float, bool, enum and
gradient variables (one more hidden). "Tiles" uses Cells inside it, wiring
its bricks into Cells' input, with an int variable of its own. The entry
uses Cells twice and Tiles once, which covers:
- overrides of every exposed type, and one left at the texture's default;
- a wired graph input, and an unwired one (it renders its default grey);
- seed offsets, at both levels of nesting;
- a host variable linked to an instance parameter;
- a non-first output, and "output" meaning the first, on channels;
- an instance's output feeding a library node.
"""
import json
import sys
import zipfile

BLEND_TYPES = ["Multiply", "Add", "Subtract", "Divide", "Max", "Min", "Switch", "Overlay", "Screen",
               "Soft Light", "Hard Light", "Color Dodge", "Color Burn", "Linear Dodge", "Linear Burn",
               "Difference", "Exclusion", "Normal"]


def node(type_name, node_id, seed=0, **props):
    return {"typeName": type_name, "id": node_id, "exportName": "", "randomSeed": seed, "properties": props}


def instance(node_id, texture, seed_offset=0, overrides=None):
    return {"typeName": "@texture", "id": node_id, "exportName": "", "ref": {"texture": texture},
            "seedOffset": seed_offset, "overrides": overrides or {}}


def con(left, right, inp, out=None):
    c = {"leftNodeId": left, "rightNodeId": right, "rightNodeInput": inp}
    if out:
        c["leftNodeOutput"] = out
    return c


def variable(var_id, var_type, name, prop, links, exposed=True):
    prop = dict(prop, name=name, displayName=name.title())
    return {"id": var_id, "type": var_type, "property": prop, "exposed": exposed,
            "linkedProperties": [{"nodeId": n, "name": p} for n, p in links]}


def point(t, r, g, b):
    return {"t": t, "color": {"r": r, "g": g, "b": b, "a": 1}}


def graph(nodes, connections, positions, variables=(), channels=None, seed=0):
    return {
        "appVersion": "0.4.1",
        "libraryVersion": "v3",
        "randomSeed": seed,
        "textureWidth": 1024,
        "textureHeight": 1024,
        "nodes": nodes,
        "connections": connections,
        "editor": {"textureChannels": channels or {}},
        "variables": list(variables),
        "scene": {"nodes": {k: {"x": x, "y": y} for k, (x, y) in positions.items()},
                  "frames": [], "comments": []},
    }


cells = graph(
    [
        node("cell", "c_cell", seed=2, scale=8),
        node("gradientmap", "c_grad"),
        {"typeName": "@graphinput", "id": "i_mask", "exportName": "", "randomSeed": 0,
         "properties": {"name": "mask", "kind": "grayscale"}},
        node("threshold", "c_thr", threshold=0.5, invert=False),
        node("blend", "c_blend", type=0, opacity=0.8),
        node("output", "o_color", name="color"),
        node("output", "o_cells", name="cells"),
    ],
    [
        con("c_cell", "c_grad", "inputImage"),
        con("i_mask", "c_thr", "image"),
        con("c_grad", "c_blend", "colorA"),
        con("c_thr", "c_blend", "colorB"),
        con("c_blend", "o_color", "image"),
        con("c_cell", "o_cells", "image"),
    ],
    {"c_cell": (0, 0), "c_grad": (250, 0), "i_mask": (0, 300), "c_thr": (250, 300),
     "c_blend": (500, 100), "o_color": (750, 0), "o_cells": (750, 150)},
    [
        variable("v_scale", "float", "scale", {"value": 8, "minValue": 1, "maxValue": 64, "step": 1},
                 [("c_cell", "scale")]),
        variable("v_colors", "gradient", "colors",
                 {"points": [point(0, 0.1, 0.1, 0.3), point(1, 0.9, 0.8, 0.5)]}, [("c_grad", "gradient")]),
        variable("v_level", "float", "level", {"value": 0.5, "minValue": 0, "maxValue": 1, "step": 0.01},
                 [("c_thr", "threshold")]),
        variable("v_flip", "bool", "flip", {"value": False}, [("c_thr", "invert")]),
        variable("v_mode", "enum", "mode", {"index": 0, "values": BLEND_TYPES}, [("c_blend", "type")]),
        # Not part of the interface: instances can't set it.
        variable("v_mix", "float", "mix", {"value": 0.8, "minValue": 0, "maxValue": 1, "step": 0.01},
                 [("c_blend", "opacity")], exposed=False),
    ],
)

tiles = graph(
    [
        node("bricks2", "t_bricks", rows=6, columns=4),
        instance("t_cells", "tex_cells", seed_offset=3, overrides={"v_scale": {"type": "float", "value": 20}}),
        node("output", "o_tiles", name="tiles"),
        node("output", "o_bricks", name="bricks"),
    ],
    [
        con("t_bricks", "t_cells", "i_mask"),
        con("t_cells", "o_tiles", "image", out="o_color"),
        con("t_bricks", "o_bricks", "image"),
    ],
    {"t_bricks": (0, 0), "t_cells": (250, 0), "o_tiles": (500, 0), "o_bricks": (500, 200)},
    [variable("v_rows", "int", "rows", {"value": 6, "minValue": 1, "maxValue": 20, "step": 1},
              [("t_bricks", "rows"), ("t_bricks", "columns")])],
)

entry_nodes = [
    node("checkerboard", "n_check", rows=4, columns=4),
    instance("n_a", "tex_cells", overrides={
        "v_scale": {"type": "float", "value": 12},
        "v_colors": {"type": "gradient", "value": {"points": [point(0, 0.4, 0.05, 0), point(0.6, 1, 0.6, 0.1),
                                                                point(1, 1, 1, 0.8)]}},
        "v_level": {"type": "float", "value": 0.3},
        "v_flip": {"type": "bool", "value": True},
        "v_mode": {"type": "enum", "value": 4},
    }),
    instance("n_b", "tex_cells", seed_offset=5),
    instance("n_c", "tex_tiles", seed_offset=1, overrides={"v_rows": {"type": "int", "value": 9}}),
    node("invert", "n_invert"),
]
entry = graph(
    entry_nodes,
    [
        con("n_check", "n_a", "i_mask"),
        con("n_c", "n_invert", "color", out="o_bricks"),
    ],
    {"n_check": (0, 0), "n_a": (250, 0), "n_b": (250, 200), "n_c": (250, 400), "n_invert": (500, 400)},
    # A host variable driving an instance's parameter.
    [variable("h_scale", "float", "cell_scale", {"value": 5, "minValue": 1, "maxValue": 64, "step": 1},
              [("n_b", "v_scale")])],
    channels={
        "albedo": {"node": "n_a", "port": "o_color"},
        "roughness": {"node": "n_a", "port": "o_cells"},
        # "output" is an instance's first output.
        "normal": {"node": "n_b", "port": "output"},
        "height": {"node": "n_c", "port": "o_tiles"},
        "ao": "n_invert",
        "metalness": {"node": "n_c", "port": "o_bricks"},
    },
    seed=7,
)

manifest = {
    "format": "texturelab.project",
    "formatVersion": 1,
    "appVersion": "0.4.1",
    "maxLibraryVersion": "v3",
    "requiredFeatures": ["textureInstances", "graphInputs"],
    "entryTexture": "tex_graph",
    "export": {"filePattern": "${project}_${name}", "destination": ""},
    "textures": [
        {"id": "tex_graph", "name": "Golden Instances", "path": "tex_graph.graph.json"},
        {"id": "tex_cells", "name": "Cells", "path": "tex_cells.graph.json"},
        {"id": "tex_tiles", "name": "Tiles", "path": "tex_tiles.graph.json"},
    ],
    "assets": [],
}

with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr(zipfile.ZipInfo("mimetype"), "application/vnd.texturelab.project+zip", compress_type=zipfile.ZIP_STORED)
    deflate = dict(compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("manifest.json", json.dumps(manifest, indent=4), **deflate)
    z.writestr("tex_graph.graph.json", json.dumps(entry, indent=4), **deflate)
    z.writestr("tex_cells.graph.json", json.dumps(cells, indent=4), **deflate)
    z.writestr("tex_tiles.graph.json", json.dumps(tiles, indent=4), **deflate)
