// The gallery cover (spec §C8): a scene's saved render, <sceneId>.render.png,
// read from the manifest's scene entries. The active scene's wins; a bad or
// misnamed one is skipped without failing the file.
//
//   node --import ./tests/ts-resolve.mjs tests/cover.ts

import { readFileSync } from "node:fs";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { unzipSync, zipSync, strToU8 } from "fflate";

import { parseProject } from "../packages/runtime/src/core/package.ts";

const here = dirname(fileURLToPath(import.meta.url));
const fixtures = resolve(here, "../../tests/fixtures");

let failures = 0;
const check = (ok: boolean, what: string, detail = "") => {
    if (ok) return;
    failures++;
    console.error(`FAIL ${what}${detail ? `\n${detail}` : ""}`);
};

const base = unzipSync(new Uint8Array(readFileSync(resolve(fixtures, "tlab/golden-instances.tlab"))));
const manifest = JSON.parse(new TextDecoder().decode(base["manifest.json"]));
const pngA = new Uint8Array(readFileSync(resolve(fixtures, "shadows/point-and-sun.png")));
const pngB = new Uint8Array(readFileSync(resolve(fixtures, "shadows/directional-sphere.png")));

/** The golden file with these scenes and extra entries. */
function withScenes(scenes: Record<string, unknown>[], active: string | undefined, extra: Record<string, Uint8Array>): Uint8Array {
    const files: Record<string, Uint8Array> = { ...base, ...extra };
    const m = { ...manifest, scenes, ...(active ? { activeScene: active } : {}) };
    for (const sc of scenes) files[String(sc.path)] = strToU8("{}");
    files["manifest.json"] = strToU8(JSON.stringify(m));
    const { mimetype, ...rest } = files;
    return zipSync({ mimetype: [mimetype!, { level: 0 }], ...rest });
}

async function coverBytes(file: Uint8Array): Promise<Uint8Array | null> {
    const project = await parseProject(file);
    try {
        if (!project.coverUrl) return null;
        return new Uint8Array(await (await fetch(project.coverUrl)).arrayBuffer());
    } finally {
        project.dispose();
    }
}
const same = (a: Uint8Array | null, b: Uint8Array) => !!a && a.length === b.length && a.every((v, i) => v === b[i]);
const scene = (id: string, render?: string) => ({ id, name: id, path: `${id}.scene.json`, ...(render ? { render } : {}) });

// No scenes: no cover (the thumbnail is the fallback).
check((await coverBytes(withScenes([], undefined, {}))) === null, "no scenes, no cover");

// One scene with a render.
check(same(await coverBytes(withScenes([scene("scn_a", "scn_a.render.png")], undefined, { "scn_a.render.png": pngA })), pngA), "a scene's render is the cover");

// The active scene's render wins over the first one's.
{
    const file = withScenes([scene("scn_a", "scn_a.render.png"), scene("scn_b", "scn_b.render.png")], "scn_b", {
        "scn_a.render.png": pngA,
        "scn_b.render.png": pngB,
    });
    check(same(await coverBytes(file), pngB), "the active scene's render wins");
}
// Active without a render: the first that has one.
{
    const file = withScenes([scene("scn_a", "scn_a.render.png"), scene("scn_b")], "scn_b", { "scn_a.render.png": pngA });
    check(same(await coverBytes(file), pngA), "falls back to another scene's render");
}
// Skipped, not fatal: another scene's name, a missing entry, not a PNG.
{
    const file = withScenes([scene("scn_a", "scn_b.render.png"), scene("scn_c", "scn_c.render.png"), scene("scn_d", "scn_d.render.png")], undefined, {
        "scn_b.render.png": pngA,
        "scn_d.render.png": strToU8("not a png"),
    });
    check((await coverBytes(file)) === null, "misnamed, missing or non-PNG renders are skipped");
}

if (failures) {
    console.error(`${failures} failure(s)`);
    process.exit(1);
}
console.log("cover: ok");
