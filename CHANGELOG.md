# Changelog

## 0.5.0 (beta)

### Project files

- **`.tlab` project files.** A single file holds every texture, image, model
  and environment of a project. Images are embedded once, untouched, so files
  are smaller and nothing is re-encoded. `.texture` files still open, and can
  still be exported.
- **Several textures in one file**, listed in the new **Project panel** with
  their images, models, environments and scenes. Each texture keeps its own
  undo history and renders.
- Files made by a newer TextureLab are refused with a message, instead of
  being opened with parts missing.

### Shader textures

- **Custom GLSL shaders** as textures. The shader's inputs, parameters and
  outputs are defined in the editor's Interface panel, and every node using
  the shader updates live as you type.
- A **Shader layout** (Ctrl+2) with an IDE-style editor: syntax highlighting,
  errors on the right line, a Problems list, and starting templates.
- **Shader libraries**: code shared between shaders through `includes`.
- **Convert to Custom Shader** turns a built-in node into an editable shader
  that renders the same pixels.
- Shaders can have up to four outputs.

### Textures as nodes

- Use any texture of the project as a node in another, with its exposed
  parameters. **Input** nodes give a texture its own inputs, as **Output**
  nodes give it outputs.
- **Create Texture from Selection** moves part of a graph into its own
  texture and uses it in its place.
- Cycles and runaway nesting are refused with an explanation.

### Presentation and rendering

- A **Presentation layout** (Ctrl+3) with a **Scene panel**: HDRI or colour
  backgrounds, transparent screenshots (📷 Copy / 💾 Save), and templates
  (Default Studio, Product on White, Dark Dramatic, Outdoor Daylight).
- **Placeable lights** (directional, spot, point) with gizmos and **shadows**,
  including a shadow-catcher floor.
- **Embedded GLB models**, several objects per scene with a material each,
  and camera bookmarks.
- **Final renders up to 4K** with supersampling, tiled on GPUs with a small
  maximum texture size.
- **Use as Cover** sets a render as the project's gallery image.
- 16-bit images and embedded HDR environments.

### Node library v4

- New textures use **node library v4**: every v3 node, plus shaders, textures
  as nodes and Input nodes.
- **Tile Sampler** tiles on every side in v4. Instances that cross an edge or
  a corner, or are thrown a long way by Random Position, come back in on the
  other side; before, one corner was left empty. A stamp now ends at its own
  edge instead of smearing its border pixels across the tile, and the
  Intensity map is read at each instance, as Mask, Size and Vector are.
- Tile Sampler takes a **Color** map that tints each instance with the colour
  under it, and its grid goes up to 128 × 128 (from 30 × 30). It only visits
  the instances that can reach a pixel, so dense grids render much faster.
- Tile Sampler has **Smooth Small Stamps**, on for new nodes: a stamp drawn
  smaller than its image is averaged instead of read at one point, so thin
  lines in it no longer come out dotted.
- **Bevel V2** has a **Tiling** option, on for new nodes: the distance to the
  nearest edge goes round the tile, so a shape that touches or sits near the
  edge of a tiling texture is bevelled without a ridge or flat along the
  seam.
- **Distance Transform** has the same **Tiling** option, on for new nodes.
- Tile Sampler has **Alternate**: every other instance, by checker, row or
  column, is turned by **Alternate Rotation**. Lentils at right angles and
  plus-and-X studs take one sampler now.
- **Stripes** has **Smooth Edges**, on for new nodes, so a leaning stripe is
  no longer jagged, and **Lean The Other Way**.
- **Directional Scratches** has an **Any** angle: scratches in up to sixteen
  directions at once, still tiling.
- **Strands**, a new generator: a clump of tapered strands for hair locks,
  grass tufts and fibres, brighter toward the tips, made to be stamped by a
  Tile Sampler.
- **Map Range** has a **Clamp Output** option that stops the result at the
  output range.
- Older textures keep the library they were made with and render exactly as
  before. Opening one offers an upgrade. v3 to v4 renames nothing. Tile
  Samplers keep their layout, with Smooth Small Stamps off, Bevel V2 and
  Distance Transform keep Tiling off, and Stripes keeps its hard edges. The
  upgrade says so when a Tile Sampler will look
  different (an Intensity map, or random values on a grid with more columns
  than rows). The bundled examples open at v4, except FoilGasket, which has
  such a grid and opens at v3.

### Launcher and interface

- Sharp launcher thumbnails on high-DPI screens.
- Layouts can be saved and restored, with a switcher for Graph, Shader and
  Presentation.
- Theme cleanup: the 2D view grid, comments and frames follow the theme and
  app font.
- The 2D view and the node thumbnails average a texture that is shown
  smaller than it is, so thin lines no longer break into dots when zoomed
  out. At its own size or larger a texture is still shown pixel for pixel.

### Fixes

- **Flood Fill V2** keeps islands one pixel wide or tall, and uses about half
  the memory at 4K. Box sizes now include the end pixel, so bounding-box
  outputs grow by one pixel.
- **Perlin Noise 3D** Wood and Marble tile without a seam. Wood rings are a
  little tighter at the centre; Marble has twice as many veins at the same
  Scale.
- Blur v2 stays within the GPU's time limit at large radii.
- Exported PNGs round each channel to the nearest step instead of rounding
  down, so they match the command-line renderer and the web runtime byte for
  byte. Earlier exports were up to one step (out of 255) darker.
- Nodes dropped from the library land under the cursor.
- Quitting with unsaved texture edits no longer crashes.
- Memory: node libraries, node settings and deleted graph nodes are freed;
  intermediate renders are pooled per resolution.
- Graph thumbnails work in a floating dock.
- Removing several textures from the launcher removes the ones selected.

### Privacy

- Crash reports are only sent after a crash or a serious graphics error, and
  file paths are removed from them. Session tracking is off.

### Compatibility

- 0.4 opens `.texture` files saved by 0.5 only if their textures are still
  on library v3 or earlier; it refuses v4 ones with a message. 0.4 can't
  open `.tlab` files.
