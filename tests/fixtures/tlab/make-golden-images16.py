#!/usr/bin/env python3
"""Writes golden-images16.tlab: a 16-bit PNG asset (spec §A10 phase 5) for
the desktop <-> web parity job (scripts/parity.sh), and the PNG on its own
for web/tests/png16.ts.

    python3 tests/fixtures/tlab/make-golden-images16.py out.tlab tests/fixtures/images/gradient16.png
    build/src/texturelab/texturelab-render out.tlab --write-tlab tests/fixtures/tlab/golden-images16.tlab

The PNG is 64 x 40 RGBA, 16 bits per channel. Its rows cycle through all
five PNG filter types, so a decoder that gets one wrong shows. Values are
smooth ramps with fine steps (below 8-bit resolution) plus a hash, so the
image differs from its 8-bit rounding everywhere.
"""
import hashlib
import json
import struct
import sys
import zipfile
import zlib

W, H = 64, 40


def value(x, y, c):
    ramp = [x / (W - 1), y / (H - 1), ((x * 7 + y * 13) % 97) / 96, 1 - 0.25 * (x / (W - 1))][c]
    fine = ((x * 31 + y * 17 + c * 5) % 23) * 9  # sub-8-bit detail
    return max(0, min(65535, int(ramp * 65000) + fine))


def png16():
    bpp = 8
    rows = []
    for y in range(H):
        rows.append(b"".join(struct.pack(">4H", *(value(x, y, c) for c in range(4))) for x in range(W)))
    out = bytearray()
    for y, row in enumerate(rows):
        f = y % 5
        prev = rows[y - 1] if y > 0 else bytes(len(row))
        filt = bytearray(len(row))
        for i in range(len(row)):
            a = row[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 0:
                p = 0
            elif f == 1:
                p = a
            elif f == 2:
                p = b
            elif f == 3:
                p = (a + b) >> 1
            else:
                pp = a + b - c
                pa, pb, pc = abs(pp - a), abs(pp - b), abs(pp - c)
                p = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
            filt[i] = (row[i] - p) & 0xFF
        out += bytes([f]) + filt

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", W, H, 16, 6, 0, 0, 0)
    data = zlib.compress(bytes(out), 9)
    # Two IDAT chunks: decoders must join them.
    half = len(data) // 2
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", data[:half]) +
            chunk(b"IDAT", data[half:]) + chunk(b"IEND", b""))


png = png16()
open(sys.argv[2], "wb").write(png)
h = hashlib.sha256(png).hexdigest()
nodes = [
    {"typeName": "image", "id": "n_image", "exportName": "", "randomSeed": 0,
     "properties": {"image": "asset:sha256:" + h}},
    # Stretches 0.30-0.32 to 0-1: 8-bit input would show 5 steps here.
    {"typeName": "maprange", "id": "n_stretch", "exportName": "", "randomSeed": 0,
     "properties": {"in_min": 0.3, "in_max": 0.32}},
]
connections = [{"leftNodeId": "n_image", "rightNodeId": "n_stretch", "rightNodeInput": "color"}]
graph = {
    "appVersion": "0.4.1", "libraryVersion": "v3", "randomSeed": 0,
    "textureWidth": 256, "textureHeight": 256,
    "nodes": nodes, "connections": connections,
    "editor": {"textureChannels": {"albedo": "n_image", "height": "n_stretch"}},
    "variables": [],
    "scene": {"nodes": {n["id"]: {"x": i * 250, "y": 0} for i, n in enumerate(nodes)}, "frames": [], "comments": []},
}
manifest = {
    "format": "texturelab.project", "formatVersion": 1, "appVersion": "0.4.1",
    "maxLibraryVersion": "v3", "requiredFeatures": [],
    "entryTexture": "tex_graph",
    "export": {"filePattern": "${project}_${name}", "destination": ""},
    "textures": [{"id": "tex_graph", "name": "Golden 16-bit Image", "path": "tex_graph.graph.json"}],
    "assets": [{"id": "sha256:" + h, "path": h + ".png", "mime": "image/png", "kind": "image",
                "size": len(png), "width": W, "height": H, "bitDepth": 16, "name": "gradient16.png",
                "origin": "project"}],
}
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr(zipfile.ZipInfo("mimetype"), "application/vnd.texturelab.project+zip", compress_type=zipfile.ZIP_STORED)
    z.writestr("manifest.json", json.dumps(manifest, indent=4), compress_type=zipfile.ZIP_DEFLATED)
    z.writestr("tex_graph.graph.json", json.dumps(graph, indent=4), compress_type=zipfile.ZIP_DEFLATED)
    z.writestr(h + ".png", png, compress_type=zipfile.ZIP_STORED)
