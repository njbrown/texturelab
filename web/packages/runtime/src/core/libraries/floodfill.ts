// BFS island search shared by v2 FloodFillNode::cpuProcess and v3
// FloodFillV2Renderer (src/texturelab/libraries/v2/floodfill.cpp,
// v3/floodfillv2.cpp), which both run the same loop.
//
// A pixel is marked visited when it's queued, so it sits in the queue at most
// once — with a FIFO queue the first push of a pixel is also its first pop,
// so this visits pixels in the same order with the same global (unwrapped)
// coordinates as marking on pop. Pixels below the threshold start out
// visited (they never join an island and never push neighbours), so the
// queue only ever holds island pixels, and after an island's search
// queue[0, count) is exactly that island — callers replay it to write their
// output instead of keeping per-island pixel lists.

/** Intensity of pixel i (RGBA float index i*4) using float32 arithmetic like the C++. */
export type IntensityFn = (pixels: Float32Array, i: number) => number;

// (r + g + b) / 3.0f — v3 FloodFillV2.
export const averageIntensity: IntensityFn = (p, i) =>
    Math.fround(Math.fround(Math.fround(p[i]! + p[i + 1]!) + p[i + 2]!) / 3);

export const wrapAround = (value: number, bound: number) => ((value % bound) + bound) % bound;

/**
 * Visited mask with every pixel whose intensity is below the threshold
 * already set. Doesn't keep a reference to `pixels`, so the caller may reuse
 * that buffer afterwards.
 */
export function belowThresholdMask(
    pixels: Float32Array,
    w: number,
    h: number,
    threshold: number,
    intensity: IntensityFn = averageIntensity,
): Uint8Array {
    const gridSize = w * h;
    const visited = new Uint8Array(gridSize);
    for (let i = 0; i < gridSize; i++) visited[i] = intensity(pixels, 4 * i) < threshold ? 1 : 0;
    return visited;
}

/** Inclusive global-coordinate bbox of an island. */
export interface IslandBounds {
    left: number;
    top: number;
    right: number;
    bottom: number;
}

/**
 * Called once per island. queueX/queueY[0, count) are the island's pixels in
 * global (unwrapped) coordinates; the arrays are reused for the next island.
 */
export type IslandFn = (bounds: IslandBounds, queueX: Int32Array, queueY: Int32Array, count: number) => void;

/**
 * 4-connected islands of not-yet-visited pixels, with wrap-around, in scan
 * order of their first pixel. `visited` (from belowThresholdMask) is updated
 * in place.
 */
export function floodFill(visited: Uint8Array, w: number, h: number, onIsland: IslandFn): void {
    const gridSize = w * h;
    // Global coords can leave [0, w) when an island wraps, so store them as-is.
    const queueX = new Int32Array(gridSize);
    const queueY = new Int32Array(gridSize);
    const bounds: IslandBounds = { left: 0, top: 0, right: 0, bottom: 0 };

    for (let y = 0; y < h; y++) {
        for (let x = 0; x < w; x++) {
            if (visited[y * w + x]) continue;

            let left = Infinity;
            let top = Infinity;
            let right = -Infinity;
            let bottom = -Infinity;
            let head = 0;
            let tail = 0;
            visited[y * w + x] = 1;
            queueX[tail] = x;
            queueY[tail++] = y;

            while (head < tail) {
                const gx = queueX[head]!;
                const gy = queueY[head++]!;

                if (gx < left) left = gx;
                if (gy < top) top = gy;
                if (gx > right) right = gx;
                if (gy > bottom) bottom = gy;

                // +x, -x, +y, -y — the C++ push order.
                for (let k = 0; k < 4; k++) {
                    const nx = k === 0 ? gx + 1 : k === 1 ? gx - 1 : gx;
                    const ny = k === 2 ? gy + 1 : k === 3 ? gy - 1 : gy;
                    const idx = wrapAround(ny, h) * w + wrapAround(nx, w);
                    if (visited[idx]) continue;
                    visited[idx] = 1;
                    queueX[tail] = nx;
                    queueY[tail++] = ny;
                }
            }

            bounds.left = left;
            bounds.top = top;
            bounds.right = right;
            bounds.bottom = bottom;
            onIsland(bounds, queueX, queueY, tail);
        }
    }
}
