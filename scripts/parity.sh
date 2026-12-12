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
if [ $# -gt 0 ]; then
    # Absolute paths: the web half runs from inside web/.
    files=(); for f in "$@"; do files+=("$(realpath "$f")"); done
else
    # The shipped examples, plus fixtures whose outputs come from embedded
    # images, as a legacy file and as a golden .tlab.
    files=("$root"/public/assets/examples/*.texture
           "$root"/tests/fixtures/legacy/images.texture
           "$root"/tests/fixtures/tlab/*.tlab)
fi

render="$root/$build/src/texturelab/texturelab-render"
[ -x "$render" ] || { echo "no texturelab-render in $build (cmake --build $build --target texturelab-render)"; exit 2; }

out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
res=256

echo "== desktop"
for f in "${files[@]}"; do
    name="$(basename "$f")"
    name="${name%.*}" # .texture or .tlab
    # Exit code 4 = some nodes skipped; still comparable.
    "$render" "$f" --out "$out/desktop/$name" --res "$res" || [ $? -eq 4 ]
done

echo "== web"
(cd "$root/web" && node tests/parity.ts --out "$out/web" --res="$res" "${files[@]}")

# The same files as .tlab packages, written by the desktop's own writer and
# read by the web's parseProject (spec M1: "the web opens .tlab").
echo "== web (.tlab)"
tlabs=()
for f in "${files[@]}"; do
    case "$f" in *.tlab) continue ;; esac
    t="$out/tlab/$(basename "$f" .texture).tlab"
    mkdir -p "$out/tlab"
    "$render" "$f" --write-tlab "$t" || [ $? -eq 4 ]
    tlabs+=("$t")
done
if [ ${#tlabs[@]} -gt 0 ]; then
    (cd "$root/web" && node tests/parity.ts --out "$out/web-tlab" --res="$res" "${tlabs[@]}")
fi

echo "== compare"
# --bad-pct 2.5: per-pixel hash noise (Copper's roughness) lands a percent or
# so of pixels in a different bucket across GPUs (Mesa llvmpipe in CI vs
# SwiftShader); the mean error stays far under the 2.0 limit. A wrong node
# shifts tens of percent.
status=0
python3 "$root/scripts/compare_renders.py" "$out/desktop" "$out/web" --bad-pct 2.5 || status=1
if [ ${#tlabs[@]} -gt 0 ]; then
    echo "== compare (.tlab)"
    python3 "$root/scripts/compare_renders.py" "$out/desktop" "$out/web-tlab" --bad-pct 2.5 || status=1
fi
exit $status
