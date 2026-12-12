#!/usr/bin/env python3
"""Compare two directories of rendered channels.

    compare_renders.py <reference> <candidate> [--exact] [--mae M] [--bad-pct P]

Each directory holds one folder per texture with one image per channel:
<channel>.png (texturelab-render) or <channel>.rgba + <channel>.json (the web
parity script, web/tests/parity.ts). Both are top row first. Only channels present in the candidate
are compared, so a desktop render made with --nodes can be the reference.

--exact      every pixel must match (before/after a refactor on one machine).
--mae M      max mean absolute difference per channel, in 8-bit levels
             (default 2.0). Cross-GPU and desktop/web renders differ slightly.
--bad-pct P  max percentage of pixels differing by more than 16 levels in any
             component (default 1.0).

Exit code 1 if any channel is out of tolerance or missing from the reference.
Needs numpy and Pillow.
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image


def load(path: Path):
    if path.suffix == ".png":
        return np.asarray(Image.open(path).convert("RGBA"), dtype=np.int16)
    meta = json.loads(path.with_suffix(".json").read_text())
    data = np.frombuffer(path.read_bytes(), dtype=np.uint8)
    return data.reshape(meta["height"], meta["width"], 4).astype(np.int16)


def find(folder: Path, channel: str):
    for ext in (".png", ".rgba"):
        p = folder / (channel + ext)
        if p.exists():
            return p
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("reference")
    ap.add_argument("candidate")
    ap.add_argument("--exact", action="store_true")
    ap.add_argument("--mae", type=float, default=2.0)
    ap.add_argument("--bad-pct", type=float, default=1.0)
    ap.add_argument("--allow", action="append", default=[],
                    help="texture/channel allowed to exceed the tolerance (reported, not failed)")
    args = ap.parse_args()

    ref_root, cand_root = Path(args.reference), Path(args.candidate)
    failures = 0
    allowed = 0
    rows = 0
    for folder in sorted(p for p in cand_root.iterdir() if p.is_dir()):
        channels = sorted({f.stem for f in folder.iterdir() if f.suffix in (".png", ".rgba")})
        for channel in channels:
            rows += 1
            key = f"{folder.name}/{channel}"
            ref_path = find(ref_root / folder.name, channel)
            if ref_path is None:
                print(f"MISSING {key} (not in reference)")
                failures += 1
                continue
            a, b = load(ref_path), load(find(folder, channel))
            if a.shape != b.shape:
                print(f"FAIL    {key}: size {a.shape[1]}x{a.shape[0]} vs {b.shape[1]}x{b.shape[0]}")
                failures += 1
                continue
            diff = np.abs(a - b)
            mae = float(diff.mean())
            bad = float((diff.max(axis=2) > 16).mean() * 100)
            if args.exact:
                ok = not diff.any()
                detail = "identical" if ok else f"{int((diff.max(axis=2) > 0).sum())} pixels differ, max {int(diff.max())}"
            else:
                ok = mae <= args.mae and bad <= args.bad_pct
                detail = f"mae {mae:6.2f}  >16: {bad:6.2f}%"
            if not ok and key in args.allow:
                allowed += 1
                print(f"allowed {key}: {detail}")
            elif not ok:
                print(f"FAIL    {key}: {detail}")
                failures += 1
            else:
                print(f"ok      {key}: {detail}")
    passed = rows - failures - allowed
    summary = f"\n{passed}/{rows} channels within tolerance" + (" (exact)" if args.exact else "")
    if allowed:
        summary += f", {allowed} known differences allowed"
    if failures:
        summary += f", {failures} FAILED"
    print(summary)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
