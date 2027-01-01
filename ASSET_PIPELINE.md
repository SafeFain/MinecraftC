# Asset pipeline

MinecraftC separates authored, generated, imported, and declarative assets:

- `assets/textures/source/` contains project-authored or adapted source PNGs.
- `assets/textures/generated/` contains reproducible output, the
  block `atlas.png`/`atlas.json` pair, and the separate
  `items_atlas.png`/`items_atlas.json` pair.
- `assets/textures/third_party/` contains imported packs with their licenses.
- `assets/textures/definitions/` contains JSON block, item, texture, style, and
  entity-material definitions. The default generated style is
  `bright-comfortable` (generator version 5); it uses dependency-free
  OKLab/OKLCH role palettes and keeps the runtime tile contracts unchanged.

The client loads `atlas.json`, `blocks.json`, and `items.json` before chunk
meshing. Logical material names are converted to atlas slots from metadata;
block faces come from `blocks.json`. Missing logical definitions retain the
compiled face/material mappings. Rendering requires a valid generated albedo
atlas; legacy atlases without semantic map declarations use runtime material-map
synthesis. Authored/imported source images retain their provenance and are not
silently substituted for malformed declared assets. The runtime atlas builds per-tile mip levels in linear light with alpha weighting
and leaf coverage preservation. The v5 block atlas retains a foundation
slot for each logical texture and appends physical variants and frames.
The grid derives from the physical count. Read the checked-in manifests
after resolving the official Heaven imports.

| Manifest under `assets/textures/generated/` | Current output |
|---|---|
| `atlas.json` | 343 logical textures, 613 physical tiles on a 25×25 grid |
| `items_atlas.json` | 458 icons in 8 columns and 58 rows |
| `entity_atlas.json` | 11 mob swatches and the item fallback |
| `entity_skins.json` | 11 mob skins and the player skin |

The [Natural Pixels](docs/natural-pixels.md#contents) package overrides 342
runtime materials. The base authoring catalog also includes an unused
copper-ore comparison tile.

Every registered `BlockTexture` now has a generated PNG loaded by its logical
metadata name. Older authored and runtime-procedural tiles are fallback-only.

## Generate and validate

The optional Natural Pixels visual package has independent palettes, pattern
choices, material sequences and item definitions. It does not change the default
generator style or outputs. Reproduce and review it with:

```sh
python3 tools/natural_pixels.py --review build-local/natural-pixels-review
python3 tests/test_natural_pixels.py
```

See [Natural Pixels](docs/natural-pixels.md) for the package and coverage contract.

From the repository root:

```bash
python3 tools/texture_generator.py --generate --validate --build-atlas \
  --build-items-atlas --build-entity-atlas --build-entity-skins \
  --seed 213785369 --output assets/textures/generated

# Default-seed CMake target also synchronizes embedded GLB skins
cmake --build build-local --target texture_generator
```

Available build switches are `--generate`, `--validate`, `--build-atlas`,
`--build-items-atlas`, `--build-entity-atlas`, `--build-entity-skins`,
`--build-ios-icon`, `--build-android-icon`, and `--build-desktop-icons`.
Run all three icon switches together after editing the floating island.
The desktop switch also writes the transparent 96×384 startup strip to
`assets/startup/island.png` (stone, grass and soil, tree, water). iOS uses
a flattened transparent copy on its launch screen. These startup assets are
independent of the texture atlas and plugin material overrides.

Generation and review options include `--seed`, `--output`,
`--candidate-count`, `--contact-sheet`, `--preview`, `--visual-report`,
the platform-icon output options, item/block definition overrides, and
repeatable `--local-seed MATERIAL=SEED`. Operations may be combined. Run
`python3 tools/texture_generator.py --help` for the complete argument list. A
local seed selects one material candidate without perturbing any other material
and is recorded in atlas metadata.

Generation combines toroidal low-frequency fields, material-specific connected
features and sparse accents. Absolute thresholds keep middle tones dominant.
Soils, turf, stone layers, grains, wood fibers, end grain, foliage and ores use
separate structures; manufactured surfaces use explicit semantic drawings.
No enlarged low-resolution noise or aliased 15-pixel domains are used.

Validation rejects non-16x16 files, undeclared palette colors, non-binary alpha,
opaque black outlines and ore outside 2-4 connected clusters. Toroidal seam
variation must remain within 2.60 times interior variation; grass sides check
horizontal wrapping and an upper turf cap. Large calm planes and limited palette
occupancy are allowed. Frequency and flat-region statistics are diagnostic
report fields rather than instructions to add noise. PNG and atlas output use
nearest-neighbor sampling with no resampling.

For visual review, generate eight deterministic candidates per material:

```bash
python3 tools/texture_generator.py --generate --validate --build-atlas \
  --seed 213785369 --candidate-count 8 --contact-sheet \
  --output assets/textures/generated
```

`contact_sheet.png` shows the first candidate in an eight-column grid; each
cell contains a native tile, a 3x enlargement and a 4x4 repeat. Further candidates
use numbered sheets. Companion JSON lists pages, candidate and local seeds.
These development files are not
part of `atlas.png` or `atlas.json`. `--preview` additionally emits
`block_preview.png` (tile, repeat, grass/structure board, and noon/dusk/cave
lighting samples), `items_contact_sheet.png`, `entity_contact_sheet.png`,
`entity_semantic_preview.png`, `mip_preview.png`, and `visual_report.json`. The report contains
OKLab lightness/chroma percentiles, role palettes, binary-alpha coverage,
edge/seam/periodicity metrics, and family structure-correlation summaries;
CMake exposes the same operation as
`cmake --build build-local --target texture_preview`.
Block and mip previews read the final PNGs, including effective local seeds;
`generation.json` and atlas metadata record effective seeds and pixel SHA-256.
Atlas assembly rejects mismatched global-seed provenance. Comparison reports
cover all materials; `texture_review.py --all-materials` writes paginated boards.

## Item icons

`definitions/item_icons.json` (version 2) declares `block_texture`, `item_sprite`, and
`block_item_icon`, plus logical names, templates, and palettes. Concrete C++
`ItemId` values are not embedded in Python. Initial templates are sword,
pickaxe, axe, shovel, hoe, stick, ingot, gem, coal, and torch; shared materials
are wood, stone, copper, iron, and gold.

The definition covers every registered non-empty item. Additional silhouettes
handle fibers, feathers, bones, arrows, crops, food, bows, shields, armor, and
flint. A C++ regression test derives logical names from the live item registry
and rejects any registered item missing from `items_atlas.json`.

Item sprites have transparent backgrounds and, unlike block textures, are not
validated for seamless repetition. Tool sprites use disjoint grip, connector and working-head masks; highlights
are clipped to their semantic part. Every icon is 16x16 RGBA, uses
only alpha 0 or 255, has no antialiasing, avoids broad pure-black outlines, and
is packed without resampling. Metadata and runtime use nearest filtering.

`block_item_icon` samples logical top, front and side materials from `blocks.json` and
composes an isometric inventory cube without changing block tiles, seamless
validation, or the existing block atlas format.

Selection starts with an authored PNG in `source/items/`, then automatic generation.
Invalid authored images or failed generation are errors by default. Explicit
`--allow-item-fallback` permits a legacy PNG and then a visible missing-resource
checker, records the generation error in metadata, and validates legacy images.
Imported overrides are copied into final `items/` so review and runtime agree.
`items_atlas.json` records source kind, generator category, tile index, grid
dimensions, and this priority. Items absent from the atlas retain the old path.

## Entity materials

`--build-entity-atlas` creates twelve 16×16 wrapping material
swatches for the eleven base mobs and the item fallback. Unlike the
legacy portrait sheet, these tiles contain hide, fleece, feather, bone, skin,
robe, or carapace patterns that remain coherent on every cuboid model part. The
4x4 atlas and its metadata are written to `generated/entity_atlas.png` and
`generated/entity_atlas.json` with nearest filtering.

`--build-entity-skins` creates twelve original 64×64 skins for the eleven base mobs
and the player under `generated/entity_skins/` plus
`generated/entity_skins.json`. Each 4x4 skin
contains named 16x16 regions for all six head faces, all six body faces,
primary and secondary limbs, detail, and fallback material. Head and body
backgrounds come from continuous cube-space fields so adjacent faces remain
coherent; eyes, mouths, muzzles, beaks, and other identifying features are
drawn as explicit overlays. Output remains nearest-filtered pixel art.

The separate Nether generator supplies the remaining eleven mob rigs,
slime and four projectiles. See [model provenance](ASSET_SOURCES.md#entity-glbs).

## Entity models and actions

The two v7 entity generators share `tools/entity_appearance.py` and emit 23
native mob GLBs with three appearance lanes each and versioned `.anim.json` graphs. GLBs hold geometry,
skins, embedded copies of the generated 64x64 entity skins, per-face UVs, and
keyframes; action graphs hold runtime layers,
masks, transitions, priorities, queues, and gameplay event times. Regenerate
with the `texture_generator` CMake target, which also updates embedded skins;
verify with `python3 tests/test_entity_models.py`.

## Add a block and material

1. Append the serialized `BlockId` before `COUNT`; never reorder existing IDs.
2. Add the logical texture name and palette/generation rule to
   `tools/texture_generator.py`, or place an authored PNG in `source/` and
   record its provenance in `ASSET_SOURCES.md`.
3. Reference the logical texture from `definitions/blocks.json`. Use `all`, or
   `top`/`bottom`/`side` face keys, followed by optional
   `front`/`back`/`left`/`right` overrides. Blocks without orientation state
   use world -Z as their front.
4. Add the corresponding item icon reference to `definitions/items.json`.
5. Regenerate, validate, and build the atlas. Do not add UV coordinates to C++.
6. Add the semantic C++ material enum/name mapping only when the new block must
   coexist with the legacy procedural compatibility atlas.
7. Follow the [validation matrix](docs/development.md#validation-and-tools).
   Check atlas mapping, mesh materials and lighting, serialized block IDs and
   the new material in a Vulkan smoke test.

For third-party art, place files under `third_party/<pack>/`, retain the
upstream license and update [asset sources](ASSET_SOURCES.md) and [credits](docs/licenses.md). Never copy assets from
Minecraft or another game without a compatible license.
## Entity model generation

Run `python3 tools/generate_entity_models.py --output assets/models/entities`
and `python3 tools/generate_nether_models.py --output assets/models/entities`
to reproduce all 23 native mob GLBs. `python3 tests/test_entity_models.py`
performs byte-for-byte regeneration plus the skin, animation, vertex semantic,
embedded PNG, and nearest-sampler contract checks.

The following v4 sections describe semantic-map contracts retained by the current
v5 pipeline. Use the v5 recipe/workbench sections for new material authoring.

## Generator v4: semantic material pipeline

The `bright-comfortable` style keeps its identifier and advances the generator
revision to 4. Definition format versions and serialized game IDs are unchanged.
Absolute thresholds from `style.json` preserve middle-color planes; material
features supply sparse connected accents instead of rank-equalized noise.
Periodic tiles may be translated as a whole to put the repeat cut at ordinary
variation, without copying borders or changing the torus topology. The seam
validator retains its 2.60 ratio limit. Palette membership, alpha, ore separation
and deterministic output are checked; minimum color occupancy and forced
fragmentation are no longer aesthetic requirements.

Functional blocks have dedicated front, top, side and bottom art. Tree species
have separate end grain. Crossed plants use PNG top-left rows, including upright
inventory sprites. Existing bed geometry selects linen face tiles. Food shapes,
material-clipped tool parts, species markings, skin-colored hands and player
hair are original hand-programmed pixel designs. No image service or external
texture pack is required. Dark volcanic materials keep their dark anchors.

Generate runtime resources and synchronized GLB skins together:

```bash
cmake --build build-local --target texture_generator
python3 tools/texture_generator.py --preview --candidate-count 1 \
  --output build-local/texture-review/current
python3 tools/texture_review.py --before /path/to/previous/generated \
  --output build-local/texture-review
```

The review tool writes native/4x/3x3 repeat comparisons, per-face functional
sheets, all item/entity sheets, and quantitative lightness, neighbor-difference
and dark-pixel statistics. Previews do not change runtime resources. Approximated
lighting previews supplement actual Vulkan checks; they do not simulate the
complete renderer. No global exposure change is part of v4.

### Leaf cutout minification

Leaf art uses connected gaps (roughly 15–19% at the default seed) and layered
leaf clusters. Runtime tile-local mip generation preserves source cutout
coverage for the six leaf materials at 8x8, 4x4 and 2x2. It retains the lowest
averaged-alpha texels as gaps, within one texel of source coverage, instead of
averaging every small hole above the 0.1 cutoff. Color downsampling still uses
uncorrected alpha-weighted levels; correction does not feed back or cross tile
borders. The terminal 1x1 mip remains averaged for distant canopies and the
opaque-leaf setting. When transparency is disabled, the shader fills gaps
with that species average at 0.55 linear-light intensity, separating shaded
interior foliage from the visible leaf clusters without adding noise.
Transparent-mode sampling and scene lighting are unchanged. `asset_definition_tests` checks the actual runtime mip data.

The follow-up art pass restores modest grass/stone/wood/leaf complexity after
the initial v3 simplification. Visual validation uses the final generated sheets and a real Vulkan startup after implementation and automated checks.

## V4 effective configuration and semantic maps

Generation requires valid repository definitions and reports malformed/missing
JSON instead of silently falling back. `style.json` global brightness, contrast,
saturation, temperature, shadow/highlight limits and every semantic palette role
are effective controls. Item material RGB arrays supply the palette anchor;
`palette_processing` controls shadow floor and chroma. `textures.json` family
`field_gain`, `radius_scale`, and `anchor_scale` control periodic fields.
Descriptive feature/shape lists are explicitly under `documentation`; they are
not promised executable art programs. Material names use all UTF-8 bytes in a
stable FNV-1a/avalanche domain. New output belongs to generator v4, independently
of world generation/save versions.

`material_profiles.json` specifies family geometry patterns, height strength,
roughness, metallic fraction and emission, with per-material overrides. Atlas
assembly writes `atlas_height.png`, `atlas_normal.png`, and `atlas_property.png`
beside albedo. Height derives from semantic material roles, not RGB brightness;
recoloring a role layout retains geometry. Air receives neutral normals and no
emission. Property R/G/B/A is roughness/metallic/emission/height, in linear space.
An optional `emission_roles` list restricts profile emission to palette
role indices; Hanging Cloud Vine uses roles 4–6 for its stardew beads. This
selection follows semantic roles even when an author changes their colors.
Normal green follows bottom-left runtime UVs while PNG rows remain top-left.
The renderer loads declared maps strictly, flips each tile and generates
independent normal/property mip levels (normal vectors renormalized). Legacy
atlases without a map declaration retain runtime synthesis. Enhanced materials
use mineral metallic response and colored self-emission; disabled material detail
continues to use the existing path. World/GI light strength remains gameplay-owned.

PNG import accepts non-interlaced RGB/RGBA/gray/gray-alpha/indexed images, all
five PNG filters, 8-bit channels and 1/2/4-bit gray/indexed data, including tRNS.
CRC, chunk boundaries, decompressed length and dimensions are checked. All icon
sources must be exactly 16×16 with bounded binary alpha and nonempty contents.
16-bit/interlaced input reports an explicit unsupported-format error.

QA retains the 2.60 seam threshold, adding separate axis metrics for OKLab color
and alpha. Directional turf caps wrap horizontally; upright sprites retain their
orientation. Periodic-origin selection translates the whole tile without copying
borders or changing connected clusters. Regression checks cover 36 seeds across
the original material set, malformed/imported PNGs, authorable knobs, provenance, compact
packing, color-independent geometry, linear-light mip values and leaf coverage.

## V5 recipes, structural masks and sequences

`definitions/recipes.json` version 1 combines local recipes with the imported
Heaven definitions. A recipe starts
with `base`, may inherit a parent, and adds ordered `texture`, `cracks`, `veins` or
`cover` layers. Each layer has independent integer `seed`, `density` (0–1), `scale`
(0.25–16), palette `role`, optional RGBA `color`, a named `mask`, and optional
`roughness`, `metallic`, `emission`, `height` overrides (0–1). Inheritance cycles,
unknown operations, invalid palettes and budget overflows fail explicitly. A child
recipe can use `overrides: {"mask-name": {"density": 0.35}}` (or a zero-based layer
index string) to override inherited layer parameters without mutating its parent.

Canonical drawing palette choices carry role IDs through material generation;
colors are applied after structure and periodic-cut decisions. Each default PNG
has a matching `.semantic.json` containing roles, coverage/role/layer masks,
property overrides, recipe digest and pixel digest. Atlas assembly rejects a
stale semantic sidecar. A recolor does not move structure or alter normals.
Examples include `mossy_stone`, `cracked_bricks`, and `glowing_crystal`; select an
example as a material's recipe in the workbench to export it.

Suitable soil, rock, ore, sand, bark and plank materials use four variants.
Variants share macro structure and use independent interior detail fields with a
boundary-zero analytical envelope. Direction-sensitive turf sides, farmland,
functional faces, foliage, glass, ice and plants remain single-variant by default.
Fire uses 16 frames at 10 FPS; lava 16 at 8 FPS; star/resonant crystals 16 at 6 FPS.
Crystal permutations retain silhouette and total radiance. Frames repeat without
per-frame GPU uploads; albedo, normal and property maps share the selected slot.

`atlas.json` version 2 records physical tiles, ordered `slots` (variant-major,
frame-minor), counts, FPS and selection seed. Slot zero in each sequence remains
its original foundation slot, allowing UI, item icons and held items to retain
the default variant/first frame. `preferred_variant` rotates the exported
sequence so a locked workbench candidate becomes that foundation image.
`atlas_sequences.bin` has magic `MCTSEQ5\0`, a little-endian uint32 logical count,
then 272-byte entries: four uint32 fields (variants, frames, FPS×1000, seed),
followed by 64 uint32 slots. The renderer validates length, counts and bounds;
legacy atlases without a declared table use identity sequences. Limits are four
variants, 16 frames, 64 combinations per material and 1024px atlas edge.

Chunk fragments select variants with an unsigned coordinate hash, retaining
44-byte vertices and greedy merges. Integer/fractional floating-origin components
preserve choices during camera movement, including negatives. GI derives stable
alpha-weighted linear color averages over complete sequences; emitter strength
continues to follow existing block lighting rules. Recipe emission controls surface
glow without changing simulation lighting. Every physical
tile has independent mips; foliage coverage includes appended custom leaf slots.
`--preview` emits `animation_preview.png` and paginated `variant_preview_*.png`.

### Local material workbench

```bash
python3 tools/texture_workbench.py
# Open http://127.0.0.1:8765
python3 tools/texture_generator.py --recipes path/to/recipes.json \
  --generate --validate --build-atlas --output path/to/output
```

The standard-library server listens only on loopback and rejects foreign
Host/Origin headers and oversized/non-JSON writes. It serves local HTML/CSS/JS;
no CDN, remote service or package dependency is required. WebGL2 is used only by
the standalone authoring tool, never by the Vulkan game. Unsupported browsers
retain 2D preview, editing, save and export. Cube lighting approximates the game;
final rendering checks must use Vulkan.

The editor exposes material/seed, variants and frame rates, inherited layer JSON,
layer parameters, palette colors, masks, animation scrubbing, cube rotation,
variant wall and noon/dusk/cave lighting. Locking captures the seed and selected
variant independently of changes to other materials. Save/restore uses
`build-local/texture-workbench/draft.json`; exports go to content-addressed
`exports/` directories and include recipes, semantic data, atlases, sequences,
derived item icons and provenance. Only **Apply to formal assets** writes the
fixed repository asset/recipe destinations. Restart the game after applying;
this first workbench version does not hot-reload the running game's resources.
