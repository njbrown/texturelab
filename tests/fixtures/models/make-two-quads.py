#!/usr/bin/env python3
"""Writes two-quads.glb: a small binary glTF for tst_meshdata.

    python3 tests/fixtures/models/make-two-quads.py tests/fixtures/models/two-quads.glb

Two nodes share one quad mesh (4 vertices, 2 triangles, 16-bit indices, UVs
but no normals or tangents). The parent node moves +2 on X; its child is
scaled -1 on X (mirrored), which flips the winding the loader must undo.
A third primitive is LINES and must be skipped.
"""
import json
import struct
import sys

positions = [(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)]
uvs = [(0, 1), (1, 1), (1, 0), (0, 0)]
indices = [0, 1, 2, 0, 2, 3]

pos_bytes = b"".join(struct.pack("<3f", *p) for p in positions)
uv_bytes = b"".join(struct.pack("<2f", *t) for t in uvs)
idx_bytes = b"".join(struct.pack("<H", i) for i in indices) + b"\0\0"  # pad to 4
blob = pos_bytes + uv_bytes + idx_bytes

gltf = {
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [
        {"mesh": 0, "translation": [2, 0, 0], "children": [1]},
        {"mesh": 0, "scale": [-1, 1, 1], "translation": [0, 3, 0]},
    ],
    "meshes": [{"primitives": [
        {"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "indices": 2},
        {"attributes": {"POSITION": 0}, "indices": 2, "mode": 1},
    ]}],
    "buffers": [{"byteLength": len(blob)}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": 0, "byteLength": len(pos_bytes), "target": 34962},
        {"buffer": 0, "byteOffset": len(pos_bytes), "byteLength": len(uv_bytes), "target": 34962},
        {"buffer": 0, "byteOffset": len(pos_bytes) + len(uv_bytes), "byteLength": 12, "target": 34963},
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3",
         "min": [-1, -1, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5126, "count": 4, "type": "VEC2"},
        {"bufferView": 2, "componentType": 5123, "count": 6, "type": "SCALAR"},
    ],
}
js = json.dumps(gltf, separators=(",", ":")).encode()
js += b" " * (-len(js) % 4)
blob += b"\0" * (-len(blob) % 4)
total = 12 + 8 + len(js) + 8 + len(blob)
out = struct.pack("<4sII", b"glTF", 2, total)
out += struct.pack("<I4s", len(js), b"JSON") + js
out += struct.pack("<I4s", len(blob), b"BIN\0") + blob
open(sys.argv[1], "wb").write(out)
