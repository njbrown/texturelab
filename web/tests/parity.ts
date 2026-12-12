// Renders .texture files in the playground with headless Chrome and writes each
// channel's pixels, for comparison against the desktop renderer
// (scripts/parity.sh drives both and compares).
//
//   node tests/parity.ts --out <dir> [--res=256] <file.texture>...
//
// Writes <dir>/<file name>/<channel>.rgba (raw RGBA8, top row first like the
// desktop's PNGs, which TextureRenderer::readNodeImage mirrors out of GL order) plus a
// <channel>.json with its width and height. Exit code 1 if any file failed to
// render or had shader errors.

import { spawn } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { basename, dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { chromium } from "playwright-core";

const here = dirname(fileURLToPath(import.meta.url));
const webRoot = resolve(here, "..");
const port = 5197; // not 5198/5199, so it runs alongside the smoke test and `yarn dev`

const args = process.argv.slice(2);
const outIndex = args.indexOf("--out");
if (outIndex < 0 || !args[outIndex + 1]) {
    console.error("usage: node tests/parity.ts --out <dir> [--res=256] <file.texture>...");
    process.exit(2);
}
const outDir = resolve(args[outIndex + 1]!);
const res = args.find((a) => a.startsWith("--res="))?.slice(6) ?? "256";
const files = args.filter((a, i) => !a.startsWith("--") && i !== outIndex + 1).map((f) => resolve(f));

const chromePath =
    process.env.CHROME_PATH ??
    ["/usr/bin/google-chrome", "/usr/bin/chromium", "/usr/bin/chromium-browser", "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"].find(
        existsSync,
    );
if (!chromePath) {
    console.error("Chrome not found; set CHROME_PATH");
    process.exit(2);
}

const server = spawn(join(webRoot, "node_modules/.bin/vite"), ["--port", String(port), "--strictPort"], {
    cwd: join(webRoot, "apps/playground"),
    // Vite colours its output on GitHub Actions even through a pipe, which
    // splits "Local:" with escape codes; ask for none, and strip any anyway.
    env: { ...process.env, NO_COLOR: "1" },
    stdio: ["ignore", "pipe", "pipe"],
});
await new Promise<void>((resolveReady, reject) => {
    let output = "";
    const fail = (why: string) => reject(new Error(`${why}\n--- vite output ---\n${output}`));
    const timer = setTimeout(() => fail("vite didn't start"), 30000);
    const collect = (d: Buffer) => {
        output += d.toString().replace(/\x1b\[[0-9;]*m/g, "");
        if (output.includes("Local:")) {
            clearTimeout(timer);
            resolveReady();
        }
    };
    server.stdout.on("data", collect);
    server.stderr.on("data", collect);
    server.on("exit", (code) => fail(`vite exited with ${code}`));
});

const browser = await chromium.launch({
    executablePath: chromePath,
    headless: true,
    args: ["--enable-gpu", "--ignore-gpu-blocklist", "--use-angle=default"],
});
const page = await browser.newPage();
await page.goto(`http://localhost:${port}/?res=${res}`);
await page.waitForFunction(() => (window as any).__playground);

let failures = 0;
for (const file of files) {
    const name = basename(file).replace(/\.(texture|tlab)$/, "");
    // .tlab packages go in as base64 and through parseProject.
    const isTlab = file.endsWith(".tlab");
    const payload = isTlab ? readFileSync(file).toString("base64") : readFileSync(file, "utf8");
    const status = await page.evaluate(async ([n, p, tlab]) => {
        const pg = (window as any).__playground;
        if (tlab) await pg.renderPackage(n, p);
        else await pg.render(n, p);
        return JSON.parse(JSON.stringify(pg));
    }, [name, payload, isTlab] as const);
    const shaderErrors = (status.warnings ?? []).filter((w: any) => w.kind === "shader-error");
    if (status.state !== "done" || shaderErrors.length) {
        failures++;
        console.log(`FAIL ${name}: ${status.error ?? status.state} ${shaderErrors.map((w: any) => w.message.split("\n")[0]).join("; ")}`);
        continue;
    }
    const dir = join(outDir, name);
    mkdirSync(dir, { recursive: true });
    for (const channel of status.channels as string[]) {
        const px = await page.evaluate((c) => (window as any).__playground.channelPixels(c), channel);
        if (!px) continue;
        // readPixels is bottom row first; flip to match the desktop PNGs.
        const gl = Buffer.from(px.data, "base64");
        const rowBytes = px.width * 4;
        const rows = Buffer.alloc(gl.length);
        for (let y = 0; y < px.height; y++) gl.copy(rows, (px.height - 1 - y) * rowBytes, y * rowBytes, (y + 1) * rowBytes);
        writeFileSync(join(dir, `${channel}.rgba`), rows);
        writeFileSync(join(dir, `${channel}.json`), JSON.stringify({ width: px.width, height: px.height }));
    }
    const skipped = (status.warnings ?? []).filter((w: any) => w.kind === "unsupported-node" || w.kind === "unknown-node");
    console.log(`ok   ${name}: ${status.channels.join(",")}${skipped.length ? `  (${skipped.length} unsupported nodes)` : ""}`);
}

await browser.close();
server.kill();
process.exit(failures ? 1 : 0);
