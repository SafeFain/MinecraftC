# Natural Pixels 1.1.0

Natural Pixels is an original 16×16 block and item texture package inspired by
general modern voxel pixel-art conventions. It is bundled on Linux, Windows,
macOS, Android and iOS and is **enabled by default**.

Open **Plugins** to change **Natural Pixels**, then restart the game.
Disable and restart to restore the base textures. Existing saved enable/disable
choices are preserved. Safe mode disables it.
This visual-only choice does not change world requirements or LAN compatibility;
each player may select their own textures. Heaven remains independently optional.

## Contents

All current logical block materials and item icons are covered, including Nether,
wood variants, doors, crops, workstations, fluids and enabled Heaven content.
Block icons sample the package's own top/front/side images.
Grass tops and sides, soils, moss, natural rock, logs, end grain and
boards have four independently drawn variants. Animations keep their frame counts
and rates. Every variant has paired normal and property maps, with tile-safe
linear-light mip filtering.

There are 342 runtime material replacements and 458 icons. The shared authoring
catalog additionally retains an unused copper-ore tile; it is generated for
comparisons but excluded from runtime replacements because no BlockTexture or
registered block currently refers to it.

Items using the sprite atlas share the selected images between inventory, hand
and dropped forms. Cuboid tools retain their models/animations and derive material
swatches from the selected item images. Custom model geometry/embedded skins,
entity skins, interface art and sky effects remain provided by their usual owners.

## Regional color and edges

In the Overworld, grass, earth, sand, gravel and rock respond to humidity,
temperature, elevation, river influence, slope and biome. Each chunk samples
four shared corners at world coordinates. Color fades underground. Superflat
uses neutral climate. Logs receive a small tint. Boards, bricks, ores and
machines keep their authored colors. These rules follow material, including
blocks placed by the player. Other dimensions and custom generators keep
their own palettes.

At close range, exposed neighboring faces contribute irregular 1–3 pixel
edges. Grass, earth, stone and sand exchange flecks of color. Damp rock can
show small moss patches. Low detail uses a one-pixel edge. Distant terrain
keeps broad climate color and drops the edge marks. This treatment applies
only when Natural Pixels wins the material override.

The mesh builder caches climate on the live chunk and includes the four
edge classes in its merge key. For opaque natural faces only, negative
vertex alpha carries an exact 24-bit integer. From low to high the fields
are material class (3 bits), four neighbors (3 bits each), moisture (5 bits)
and warmth (4 bits). The vertex shader restores full opacity before shading.
No climate information is stored in world data or sent over LAN.

## Authoring and reproduction

```sh
python3 tools/natural_pixels.py
python3 tools/natural_pixels.py --review build-local/natural-pixels-review
python3 tools/natural_pixels.py --output build-local/natural-pixels-regenerated
python3 tests/test_natural_pixels.py
```

For fixed-camera Vulkan comparisons, run the built test executable
`vulkan_ui_smoke assets --natural-textures` with
`MINECRAFTC_NATURAL_REVIEW=1`. The system temporary directory receives
`natural-surface-*.ppm` captures of synthetic wet and dry ground, grass,
timber, Nether and Heaven materials, and a distant view. The test also
reports median mesh build time and GPU frame time when timestamps are
available. To compare a previous package, point the executable at a
separate checkout's assets (including its shaders and sibling examples),
set `MINECRAFTC_NATURAL_BASELINE=1` for that run only, and use a separate
temporary directory. The baseline omits environment data.

The first command updates only this package. The default texture generator never
exports into this package. `authoring.json` snapshots palettes, patterns, item
templates, normal/property profiles and material sequence choices; update this
file and the pattern drawing code together for deliberate art changes. Shared
helpers provide deterministic seed domains, PNG encoding, semantic masks,
physical maps and isometric block icons.

Review output contains all material comparisons, enlarged/native tiles, 3×3
repeats, icon boards and five mip levels. It is development output, not shipped
runtime content. `resources.sha256.json` inventories package bytes for mobile
Title Storage materialization and installation/release checks.
Tile PNGs use stored DEFLATE so zlib and zlib-ng reproduce identical resource
bytes. Review-only large PNGs may use normal compression.

The package's `mod.json` uses `package_format: 1`, `visual_only: true`,
`enabled_by_default: true`, and `after: ["official_heaven"]`. It has no native
module or required Heaven dependency. PNG paths are package-relative. Existing
plugin ordering decides overlapping replacements; later visual overrides win,
and a failed registration rolls back the complete package.

All new pixel artwork and authoring palettes are CC0-1.0. No official Minecraft
images or third-party resource-pack assets are included. See the package license
and [asset sources](../ASSET_SOURCES.md).
