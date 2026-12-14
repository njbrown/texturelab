# The .tlab package format

A `.tlab` file is a TextureLab project: one ZIP archive holding a manifest, the
textures, the shared shader libraries, the presentation scenes and the embedded
assets. The desktop reader is `src/texturelab/package/tlab.cpp` and the web
reader is `web/packages/runtime/src/core/package.ts`. The two run the same
checks.

The JSON entries are described by the JSON Schemas (draft 2020-12) in this
folder. `web/tests/schema.ts` validates every fixture package against them in
CI.

| Entry | Schema |
| --- | --- |
| `manifest.json` | [manifest.schema.json](manifest.schema.json) |
| `<textureId>.graph.json` | [graph.schema.json](graph.schema.json) |
| `<textureId>.shader.json` | [shader.schema.json](shader.schema.json) |
| `<sceneId>.scene.json` | [scene.schema.json](scene.schema.json) |

## Layout

```
example.tlab
├── mimetype                 first entry, STORED: application/vnd.texturelab.project+zip
├── manifest.json            the index
├── thumbnail.png            project thumbnail (optional)
├── <textureId>.graph.json   a graph texture
├── <textureId>.shader.json  a shader texture's interface
├── <textureId>.shader.glsl  a shader texture's code
├── <name>.lib.glsl          a shared shader library
├── <sceneId>.scene.json     a presentation scene
├── <sceneId>.render.png     a scene's saved render (the web gallery cover)
└── <sha256>.<ext>           an asset: png, jpg, webp, glb or hdr
```

- **Flat.** Every entry sits at the root and its suffix says what kind it is.
  An entry name is a single segment of `[A-Za-z0-9._-]`, at most 255
  characters, and doesn't start with `.`. The whole file is refused if any
  entry name breaks this rule (for example, one containing `/` or `\`), or if
  two entries share a name.
- **Ids.** Texture, scene and library ids are 1 to 64 characters of
  `[A-Za-z0-9_-]`. An asset is named by the lowercase hex sha256 of its bytes.
  The fixed names (`mimetype`, `manifest.json`, `thumbnail.png`) can't collide
  with these.
- **The manifest is the index.** Readers find entries through the manifest and
  never by listing the zip. Apart from `mimetype` and `thumbnail.png`, any
  entry the manifest doesn't name is ignored.
- **Detection.** A package starts with `PK\x03\x04`. The first entry must be
  `mimetype`, stored uncompressed, holding exactly
  `application/vnd.texturelab.project+zip`. Otherwise the file isn't a
  package.
- **Compression.** JSON and GLSL entries are DEFLATEd. Images, models, HDRs,
  `thumbnail.png` and scene renders are STORED, because they are already
  compressed.
- **Limits** (both readers): at most 10,000 entries, 512 MiB per entry
  uncompressed, 2 GiB in total, and a compression ratio of at most 200:1 for
  entries over 1 MiB. The desktop also limits images and environments to
  16384 pixels a side and models to 512 MiB. The web checks the size of
  images only.

## Entries

### manifest.json (`manifest.schema.json`)

- **`format`** is `"texturelab.project"`.
- **`formatVersion`**, **`appVersion`** and **`maxLibraryVersion`** are for
  versioning (see below).
- **`requiredFeatures`** and **`optionalFeatures`** are the feature lists
  (see below).
- **`entryTexture`** is the texture that opens first. If it names a shader
  texture, the first graph texture opens instead. If the key is absent, the
  first texture opens.
- **`textures`** must have at least one entry. A graph texture is
  `{id, name, path: "<id>.graph.json"}`. A shader texture is
  `{id, name, kind: "shader", path: "<id>.shader.json", code: "<id>.shader.glsl"}`.
- **`assets`**: each entry is `{id: "sha256:<hex>", path: "<hex>.<ext>", kind, mime, size, …}`.
  - `kind` is `image`, `model` (GLB) or `environment` (Radiance HDR).
  - Images and environments also carry `width`, `height` and `bitDepth`.
    Models carry `vertices` and `triangles`.
  - `name` is the original file name.
  - `origin` is `"project"` (kept until the user deletes it) or `"auto"`
    (dropped at save time once nothing refers to it).
- **`export`** is `{filePattern, destination}`, shared by every texture.
- **`shaderLibraries`**: each entry is `{name, path: "<name>.lib.glsl", includes}`.
  The key is only written when the file has libraries.
- **`scenes`**: each entry is
  `{id, name, path: "<id>.scene.json", render?: "<id>.render.png"}`.
  **`activeScene`** names the scene shown when the file opens. Both keys are
  only written when the file has scenes.

Graphs and scenes refer to assets as `"asset:sha256:<hex>"` and to built-ins
as `"builtin:<name>"`.

### &lt;textureId&gt;.graph.json (`graph.schema.json`)

A graph texture uses the legacy `.texture` schema without the file-level keys.
It contains:

- `libraryVersion`, `textureWidth`/`textureHeight` (a power of two from 32 to
  4096) and `randomSeed`;
- `nodes`, `connections`, `scene` (the editor layout) and
  `editor.textureChannels`;
- `variables`, `variablePresets` and `activePreset`;
- `interface`, a cache of the texture's signature (its `@graphinput` inputs,
  `output` nodes and exposed variables). It is recomputed on load, and the
  graph wins if the two disagree.

Format-level node types start with `@` and never come from the node library:

- `@texture` is another texture of the file used as a node: `ref.texture`,
  `seedOffset` and `overrides`, keyed by parameter id.
- `@graphinput` is an input port of the texture.

In a package, connections always carry `leftNodeOutput` and channels use the
`{node, port}` form. Readers also accept the legacy forms: no
`leftNodeOutput` means `"output"`, and a channel can be a bare node id. The
graph's own `id` and `name` are only for readability: the manifest's values
win.

### &lt;textureId&gt;.shader.json (`shader.schema.json`)

A shader texture's interface:

- `inputs`: `{id, name, label?, kind: color|grayscale}`;
- `params`: `{id, name, label?, group?, type, default?, min?, max?, step?, options?}`;
- `outputs`: 1 to 4, shaped like the inputs;
- `clampOutput`, `includes` (library names) and `preview`.

Some rules can't be expressed in JSON Schema, and are checked by
`ShaderDefinition::validate()` (desktop) and `validateShaderDefinition()` (web):

- ids are unique;
- GLSL names don't clash;
- input names aren't reserved;
- each default lies within its min and max;
- the shader stays within the WebGL2 budgets.

A shader.json that fails these checks still loads. The texture lists its
problems, and the desktop writes the file back unchanged until the interface
is edited. Such a file can therefore fail the schema and still be a readable
package.

### &lt;sceneId&gt;.scene.json (`scene.schema.json`)

A presentation scene contains:

- `objects`: meshes with a texture's channels on them. An object whose
  `material.shadowCatcher` is true is the floor.
- `lights`: directional, point or spot, at most 8.
- `environment`, with its `background`;
- `camera`: `active` and `cameras`;
- `post` and `render`.

The scene's name lives in the manifest entry, not in the scene.json. Readers
are lenient: a wrong type falls back to the default, and out-of-range numbers
are clamped to the ranges in the schema.

## Versioning

- **`formatVersion`** versions the layout. It is 1 today. A reader refuses a
  file whose `formatVersion` is newer than the one it knows ("needs a newer
  TextureLab"). A missing or non-positive value means the file is damaged.
- **`maxLibraryVersion`** is the newest node library any texture uses. Each
  graph also records its own `libraryVersion`, so v2 and v3 textures can live
  in the same file. A reader refuses a library version it doesn't know.
- **`requiredFeatures`** lists the format features the file *actually uses*:
  `customShaders`, `textureInstances`, `multiOutput`, `graphInputs`,
  `shaderLibraries`, `assetModels` and `hdrAssets`. The writer recomputes the
  list on every save, so a file that uses none of them opens in the oldest
  reader. A reader **refuses the whole file** if it lists a feature the reader
  doesn't know. It never loads such a file partially. Adding a feature means
  adding it to both readers' known lists and to the enum in
  `manifest.schema.json`.
- **`optionalFeatures`** lists additions an older reader can safely ignore.
  Today the only one is `presentationScenes`. Readers never refuse a file
  because of these features.
- An unknown texture `kind` or asset `kind` is also refused as "needs a newer
  TextureLab".

## How readers treat what they don't know

- **Unknown keys are kept.** The desktop writes back unknown keys in all of
  these places:
  - the manifest's top level;
  - texture, asset and scene entries;
  - a graph's top level and its `scene`;
  - `@texture` nodes;
  - shader.json, and each of its ports and params;
  - a scene's top level, and its objects, lights, cameras, environment,
    background, post and render blocks.

  A library node the build doesn't know is skipped when the graph loads. It
  is written back verbatim, together with its connections and position. The
  schemas therefore allow additional properties wherever keys must survive a
  round trip.
- **Required content that is bad makes the file damaged.** This covers a
  missing or unreadable manifest, graph, shader.json, shader code or library,
  a bad or duplicate texture id or library name, a missing entry texture, and
  an asset whose hash, mime type or header doesn't match. For texture ids,
  the desktop enforces the id pattern, while the web only requires a
  non-empty, unique id.
- **Optional content that is bad is skipped, not fatal:**
  - A scene with a bad or duplicate id, or with a missing or unparsable
    scene.json, is left out. The file still opens.
  - A scene `render` is used as the gallery cover only when it is exactly
    `<sceneId>.render.png` and is a PNG. Any other render is ignored, and the
    scene is kept.
  - A `thumbnail.png` that isn't a PNG is ignored.
  - Inside a graph:
    - connections whose ends didn't load are dropped;
    - a connection that would close a cycle is dropped;
    - variable links to missing properties are dropped;
    - an override for a parameter that's gone, or whose type changed, is kept
      but ignored.
