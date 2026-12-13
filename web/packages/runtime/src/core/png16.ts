// 16-bit PNG decoding (spec §A9 "16-bit images"). Browsers' createImageBitmap
// reduces 16 bits per channel to 8, so these are decoded here and uploaded as
// float, matching the desktop's RGBA16 upload.

import { unzlibSync } from "fflate";

export interface Png16 {
    width: number;
    height: number;
    /** RGBA, 0-1, top row first. */
    data: Float32Array;
}

const SIGNATURE = [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a];

/** A PNG with 16 bits per channel (IHDR bit depth at byte 24). */
export function isPng16(b: Uint8Array): boolean {
    return b.length > 29 && SIGNATURE.every((v, i) => b[i] === v) && b[24] === 16;
}

/**
 * Decodes a non-interlaced 16-bit grey, grey+alpha, RGB or RGBA PNG. Null for
 * anything else (interlaced, damaged): the caller falls back to the browser.
 */
export function decodePng16(b: Uint8Array): Png16 | null {
    if (!isPng16(b)) return null;
    const view = new DataView(b.buffer, b.byteOffset, b.byteLength);
    let width = 0;
    let height = 0;
    let colorType = -1;
    let interlace = 0;
    const idat: Uint8Array[] = [];
    let pos = 8;
    while (pos + 8 <= b.length) {
        const length = view.getUint32(pos);
        const type = String.fromCharCode(b[pos + 4]!, b[pos + 5]!, b[pos + 6]!, b[pos + 7]!);
        const start = pos + 8;
        if (start + length > b.length) return null;
        if (type === "IHDR") {
            width = view.getUint32(start);
            height = view.getUint32(start + 4);
            colorType = b[start + 9]!;
            interlace = b[start + 12]!;
        } else if (type === "IDAT") {
            idat.push(b.subarray(start, start + length));
        } else if (type === "IEND") {
            break;
        }
        pos = start + length + 4; // + CRC
    }
    const channels = { 0: 1, 2: 3, 4: 2, 6: 4 }[colorType];
    if (!channels || interlace !== 0 || width < 1 || height < 1 || width * height > 16384 * 16384) return null;

    let compressed: Uint8Array;
    if (idat.length === 1) compressed = idat[0]!;
    else {
        compressed = new Uint8Array(idat.reduce((n, c) => n + c.length, 0));
        let o = 0;
        for (const c of idat) {
            compressed.set(c, o);
            o += c.length;
        }
    }
    let raw: Uint8Array;
    try {
        raw = unzlibSync(compressed);
    } catch {
        return null;
    }
    const bpp = channels * 2;
    const stride = width * bpp;
    if (raw.length < (stride + 1) * height) return null;

    // Unfilter in place, row by row (filter byte first).
    const rows = new Uint8Array(stride * height);
    for (let y = 0; y < height; y++) {
        const filter = raw[y * (stride + 1)]!;
        const src = y * (stride + 1) + 1;
        const dst = y * stride;
        const prev = dst - stride;
        for (let x = 0; x < stride; x++) {
            const a = x >= bpp ? rows[dst + x - bpp]! : 0;
            const up = y > 0 ? rows[prev + x]! : 0;
            const c = y > 0 && x >= bpp ? rows[prev + x - bpp]! : 0;
            let v = raw[src + x]!;
            switch (filter) {
                case 0:
                    break;
                case 1:
                    v += a;
                    break;
                case 2:
                    v += up;
                    break;
                case 3:
                    v += (a + up) >> 1;
                    break;
                case 4: {
                    const p = a + up - c;
                    const pa = Math.abs(p - a);
                    const pb = Math.abs(p - up);
                    const pc = Math.abs(p - c);
                    v += pa <= pb && pa <= pc ? a : pb <= pc ? up : c;
                    break;
                }
                default:
                    return null;
            }
            rows[dst + x] = v & 0xff;
        }
    }

    const data = new Float32Array(width * height * 4);
    const sample = (i: number) => ((rows[i]! << 8) | rows[i + 1]!) / 65535;
    for (let p = 0; p < width * height; p++) {
        const s = p * bpp;
        const d = p * 4;
        if (channels <= 2) {
            const g = sample(s);
            data[d] = data[d + 1] = data[d + 2] = g;
            data[d + 3] = channels === 2 ? sample(s + 2) : 1;
        } else {
            data[d] = sample(s);
            data[d + 1] = sample(s + 2);
            data[d + 2] = sample(s + 4);
            data[d + 3] = channels === 4 ? sample(s + 6) : 1;
        }
    }
    return { width, height, data };
}
