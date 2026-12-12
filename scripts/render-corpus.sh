#!/usr/bin/env bash
# Renders the whole fixture corpus (tests/fixtures, the shipped examples and
# node demos) with every node, for before/after comparisons on one machine:
#
#   scripts/render-corpus.sh build /tmp/before      # on the old commit
#   scripts/render-corpus.sh build /tmp/after       # on the new one
#   scripts/compare_renders.py /tmp/before /tmp/after --exact
#
# Rendering is deterministic per GPU and driver, so --exact is the gate for
# refactors that must not change pixels (spec M0/M6). Images from different
# GPUs aren't comparable this way; use the tolerance mode for those.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
build="${1:?build dir}"
out="${2:?output dir}"
res="${RES:-256}"
render="$root/$build/src/texturelab/texturelab-render"
[ -x "$render" ] || { echo "no texturelab-render in $build"; exit 2; }

status=0
while IFS= read -r -d '' f; do
    rel="${f#"$root"/}"
    name="$(echo "${rel%.*}" | tr '/' '_')" # .texture or .tlab
    "$render" "$f" --out "$out/$name" --res "$res" --nodes || {
        code=$?
        # 4 = some nodes skipped (the forward-compat fixture): expected.
        [ $code -eq 4 ] || { echo "FAILED ($code): $rel"; status=1; }
    }
done < <(find "$root/tests/fixtures" "$root/public/assets/examples" "$root/public/assets/nodes" \( -name '*.texture' -o -name '*.tlab' \) -print0 | sort -z)
exit $status
