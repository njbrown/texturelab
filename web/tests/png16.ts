// The 16-bit PNG decoder (spec §A9): exact values from the fixture, whose
// rows use all five filters and whose data spans two IDAT chunks.
//
//   node --import ./tests/ts-resolve.mjs tests/png16.ts

import { readFileSync } from "node:fs";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";

import { decodePng16, isPng16 } from "../packages/runtime/src/core/png16.ts";

const here = dirname(fileURLToPath(import.meta.url));
const png = new Uint8Array(readFileSync(resolve(here, "../../tests/fixtures/images/gradient16.png")));

let failures = 0;
const check = (ok: boolean, what: string) => {
    if (!ok) {
        failures++;
        console.log(`FAIL ${what}`);
    }
};

// As make-golden-images16.py writes it.
const W = 64;
const H = 40;
const value = (x: number, y: number, c: number) => {
    const ramp = [x / (W - 1), y / (H - 1), ((x * 7 + y * 13) % 97) / 96, 1 - 0.25 * (x / (W - 1))][c]!;
    const fine = ((x * 31 + y * 17 + c * 5) % 23) * 9;
    return Math.max(0, Math.min(65535, Math.trunc(ramp * 65000) + fine));
};

check(isPng16(png), "recognised as 16-bit");
const img = decodePng16(png);
check(!!img && img.width === W && img.height === H, "size");
if (img) {
    let bad = 0;
    for (let y = 0; y < H; y++)
        for (let x = 0; x < W; x++)
            for (let c = 0; c < 4; c++) {
                const got = Math.round(img.data[(y * W + x) * 4 + c]! * 65535);
                if (got !== value(x, y, c) && bad++ < 3) console.log(`  (${x},${y}).${c}: ${got} != ${value(x, y, c)}`);
            }
    check(bad === 0, `every sample exact (${bad} wrong)`);
}
// An 8-bit PNG isn't ours to decode.
const eight = png.slice();
eight[24] = 8;
check(!isPng16(eight) && decodePng16(eight) === null, "8-bit falls back to the browser");
// Truncated data doesn't throw.
check(decodePng16(png.subarray(0, 200)) === null, "truncated: null");

console.log(failures ? `${failures} failed` : "png16: all passed");
process.exit(failures ? 1 : 0);
