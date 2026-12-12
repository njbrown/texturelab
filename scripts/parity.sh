#!/usr/bin/env bash
# Desktop <-> web render parity: renders the same .texture files with the
# desktop renderer (texturelab-render) and the web runtime (headless Chrome,
# web/tests/parity.ts) and compares every channel.
#
#   scripts/parity.sh [build-dir] [files...]
#
# Defaults: build dir "build", files = the shipped examples. Needs a built
# texturelab-render, `yarn install` in web/, Chrome (or CHROME_PATH), and
# python3 with numpy + Pillow. Exit code 1 on any mismatch.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
build="${1:-build}"
[ $# -gt 0 ] && shift
if [ $# -gt 0 ]; then files=("$@"); else files=("$root"/public/assets/examples/*.texture); fi

render="$root/$build/src/texturelab/texturelab-render"
[ -x "$render" ] || { echo "no texturelab-render in $build (cmake --build $build --target texturelab-render)"; exit 2; }

out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
res=256

echo "== desktop"
for f in "${files[@]}"; do
    name="$(basename "$f" .texture)"
    # Exit code 4 = some nodes skipped; still comparable.
    "$render" "$f" --out "$out/desktop/$name" --res "$res" || [ $? -eq 4 ]
done

echo "== web"
(cd "$root/web" && node tests/parity.ts --out "$out/web" --res="$res" "${files[@]}")

echo "== compare"
# Known, deliberate differences (see notes/TEXTURELAB_NEXT_SPEC.md, M0):
# polygon "sides" saved as fractional strings (Grenade 4.72, Screws 8.4) are
# rounded by the desktop (jsonutils::getLong) and truncated by the web runtime
# (getTruncatedInt, matching the Electron app). Reported, not failed, until
# one side changes.
#
# --bad-pct 2.5: per-pixel hash noise (Copper's roughness) lands a percent or
# so of pixels in a different bucket across GPUs (Mesa llvmpipe in CI vs
# SwiftShader); the mean error stays far under the 2.0 limit. A wrong node
# shifts tens of percent.
python3 "$root/scripts/compare_renders.py" "$out/desktop" "$out/web" --bad-pct 2.5 \
    --allow Grenade/albedo --allow Grenade/height --allow Grenade/normal \
    --allow Grenade/roughness --allow Screws/normal --allow Screws/roughness
