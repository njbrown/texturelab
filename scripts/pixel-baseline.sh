#!/usr/bin/env bash
# The render refactor's gate (spec M6): zero pixel difference across every
# fixture before and after. Renders every node of every fixture, exactly as
# it is on the GPU (RGBA32F), and compares two such runs bit for bit.
#
#   scripts/pixel-baseline.sh <build-dir> <out-dir>   render a baseline
#   scripts/pixel-baseline.sh --compare <a> <b>       compare two baselines
#
# Needs a GL display (the app's own renderer). The infinite-loop shader
# fixture is left out: it's meant to hang a GPU.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"

if [[ "${1:-}" == "--compare" ]]; then
    a="$2"
    b="$3"
    exec python3 - "$a" "$b" <<'EOF'
import os, struct, sys, hashlib
a, b = sys.argv[1], sys.argv[2]
def files(d):
    out = {}
    for base, _, names in os.walk(d):
        for n in names:
            if n.endswith(".f32"):
                p = os.path.join(base, n)
                out[os.path.relpath(p, d)] = p
    return out
fa, fb = files(a), files(b)
missing = sorted(set(fa) - set(fb))
extra = sorted(set(fb) - set(fa))
diff = []
for k in sorted(set(fa) & set(fb)):
    x = open(fa[k], "rb").read()
    y = open(fb[k], "rb").read()
    if x == y:
        continue
    if len(x) != len(y):
        diff.append((k, "size %d vs %d" % (len(x), len(y))))
        continue
    n = len(x) // 4
    vx = struct.unpack("%df" % n, x)
    vy = struct.unpack("%df" % n, y)
    worst = 0.0
    count = 0
    for p, q in zip(vx, vy):
        if p != q and not (p != p and q != q):
            count += 1
            worst = max(worst, abs(p - q))
    diff.append((k, "%d of %d values differ, max %g" % (count, n, worst)))
print("%d textures compared" % len(set(fa) & set(fb)))
for k in missing:
    print("MISSING in second:", k)
for k in extra:
    print("EXTRA in second:", k)
for k, why in diff:
    print("DIFFERS:", k, "-", why)
ok = not missing and not extra and not diff
print("IDENTICAL" if ok else "DIFFERENT")
sys.exit(0 if ok else 1)
EOF
fi

build="${1:?build dir}"
out="${2:?out dir}"
render="$build/src/texturelab/texturelab-render"
mkdir -p "$out"

run() {
    local file="$1" dir="$2"
    shift 2
    # 4: nodes skipped on load (the forward-compat fixture), still rendered.
    "$render" "$file" --out "$dir" --res 256 --raw --all-textures "$@" || [[ $? == 4 ]]
}

for f in "$root"/tests/fixtures/legacy/*.texture "$root"/tests/fixtures/forward/*.texture \
         "$root"/tests/fixtures/tlab/*.tlab "$root"/tests/fixtures/render/*.tlab \
         "$root"/public/assets/examples/*.texture; do
    name="$(basename "$f")"
    run "$f" "$out/$name"
done
# The examples once more on the current library, as the upgrade prompt does.
for f in "$root"/public/assets/examples/*.texture; do
    run "$f" "$out/migrated/$(basename "$f")" --migrate
done
echo "baseline in $out: $(find "$out" -name '*.f32' | wc -l) textures"
