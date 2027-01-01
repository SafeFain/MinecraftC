# Asset source record

Use one section per original or generated asset family.

Current regeneration uses generator v5. Dated creation/revision entries below
retain their original versions and licenses; consult generated manifests for the
current seed, formats and hashes. Optional Heaven authoring resources now live
under `assets/plugins/official_heaven/`; shared atlases are derived output.

## Player outfits

Ranger, Navigator, Maple and Starlight are original procedural outfits defined
by the palettes and face drawing rules in [PlayerSkin.cpp](src/core/PlayerSkin.cpp).
They are generated locally at runtime under the project license (GPL-3.0-only).
They use the existing player skeleton. Imported PNGs remain user content and
are not bundled with the game.

## Natural Pixels (2026-10-25)

- Logical names: all 342 runtime block materials and 458 item icons, including
  native Nether and optional Heaven. The authoring set also retains the legacy
  copper-ore tile for comparisons; it is not a runtime replacement.
- Paths: `assets/plugins/official_natural_textures/`; independent authoring data
  in `authoring.json`, packaged definitions in `materials/` and `item_icons/`.
- Creator/tool: original MinecraftC procedural pixel artwork,
  `tools/natural_pixels.py` with shared semantic drawing/map/PNG helpers.
- Seed: 645108391; authoring revision 2; shared generator v5 contracts.
- Version 1.1.0 adds original procedural soil, tuft, weathered rock, bark,
  wood grain and leaf patterns, with independent structural variants.
- References: broad modern voxel pixel-art conventions; no external images,
  Mojang assets, downloaded textures, or copied official palettes/pixel layouts.
- License: artwork/palettes CC0-1.0; tool code GPL-3.0-only.
- Reproduce: `python3 tools/natural_pixels.py`; add
  `--review build-local/natural-pixels-review` for paginated comparisons, 3x3
  repeats, native/enlarged tiles, item boards and mip previews.

## Floating island startup artwork

MinecraftC's original floating island, tree and waterfall were drawn with the
deterministic `island_art` recipe on 2026-12-12. All four 96×96 pixel layers
in `assets/startup/island.png`, the desktop icons in `packaging/icons/`, the
Android launcher and the iOS app and launch images share this source. The
artwork uses the project GPL-3.0-only license and has no external image inputs.

Rebuild the default-seed artwork from the repository root with
`python3 tools/texture_generator.py --build-ios-icon --build-android-icon --build-desktop-icons`.

## Template

- Logical names:
- Local paths:
- Creator/tool:
- Creation date:
- Seed and generator version:
- Source or reference URLs:
- License:
- Modifications:

## Procedural voxel textures

- Logical names: every entry in `assets/textures/definitions/textures.json`,
  covering registered block faces and retained material definitions
- Local paths: `assets/textures/generated/`
- Creator/tool: `tools/texture_generator.py`
- Seed and generator version: current atlas metadata records both; generator v5,
  visual style `bright-comfortable`. Format and physical-slot metadata are recorded
  in the generated manifests; do not infer current formats from older creation records.
- License: original project-generated assets

### Heaven sanctuary materials

- Logical names: `aether_grass_top`, `aether_grass_side`, `aether_soil`,
  `cloudstone`, `sunstone`, `skyroot_log`, `skyroot_log_top`, `skyroot_leaves`,
  `star_crystal`, `starflower`
- Local paths: `assets/textures/generated/` and `assets/textures/generated/items/`
- Creator/tool: `tools/texture_generator.py`
- Creation date: 2026-08-23
- Seed and generator version: atlas metadata records the deterministic seed;
  generator version 3, visual style `bright-comfortable`, format version 1
- Visual references: broad sky-island ecology references only; no external
  texture files or protected pixels were imported
- License: original project-generated assets

## Procedural entity materials

- Logical names: cow, pig, sheep, chicken, zombie, skeleton, spider, blastling,
  villager, zombie_villager, iron_golem and item. The skin manifest replaces
  the item fallback with the player. The iron golem has a separate license record below.
- Local paths: `assets/textures/generated/entities/`, `assets/textures/generated/entity_atlas.png`, `assets/textures/generated/entity_skins/`
- Creator/tool: `tools/texture_generator.py --build-entity-atlas --build-entity-skins`
- Creation date: 2026-07-27; semantic skins upgraded 2026-07-29; villager and
  zombie-villager materials added 2026-08-25
- The current atlas and skin manifests record generator v5, seed 213785369,
  style `bright-comfortable` and format version 1.
- Visual references: https://www.minecraft.net/en-us/article/minecraft-mobs and the CC0 references recorded in `assets/textures/LICENSE.md`
- License: see [entity textures](assets/textures/LICENSE.md#generated-entity-textures) and the family records below.

## Entity GLBs

The files under `assets/models/entities/` are original, deterministic
MinecraftC assets. Generator version, seed, coordinate contract, and original
CC0-1.0 terms are documented in that directory's README; the later iron-golem
family retains the repository-license record below. They contain no copied
Minecraft/Mojang model or texture data.

Appearance revision 7 adds original procedural cuboids, village clothing and
three atlas lanes per native species using `tools/entity_appearance.py`.
The new details inherit each model family's license. All 23 native mobs
retain motion revision 6 and their adjacent action graphs. Grounded species
have species-specific seamless walking cycles; hostile models add
original attack clips and event metadata. Embedded textures are generated by
the shared entity-skin pipeline; no online texture files are imported.

## Clean natural material revision (2026-09-05)

- Tool: `tools/texture_generator.py`, generator revision 3, seed 213785369.
- Scope: all generated block/item/entity PNGs and atlases; four species end-grain
  tiles, functional face tiles, semantic food/tool silhouettes and synchronized
  embedded entity/player skins.
- Original deterministic programmatic pixel art; no external pixels, models,
  textures or AI image assets were imported. Existing geometry and animation
  data are unchanged. Existing asset licenses remain applicable.
- Visual QA: `tools/texture_review.py`; actual renderer lighting is unchanged.

## Held weapon and tool models (2026-10-03)

Original programmatic cuboid models and a deterministic pixel palette atlas,
implemented in `src/renderer/HeldToolModel.cpp`; no imported models or textures.
Licensed under the repository GPL-3.0-only license. Existing inventory icons
and player-skin provenance remain as recorded above.

## Classic fishing

Five new 16×16 inventory sprites (fishing rod, raw/cooked cod and salmon) are
original deterministic procedural artwork generated from `item_icons.json`
using `tools/texture_generator.py`, v5, seed 213785369, under CC0-1.0. The runtime
rod model, bobber, fish line and procedural fishing sounds are original
MinecraftC GPL-3.0-only work. No external artwork or audio was imported.

## Hanging Cloud Vine stardew (2026-10-04)

The cyan-white stardew beads, hanging tendrils and refreshed vine item icon are
original deterministic programmatic pixel art, generated by
`tools/texture_generator.py` v5 with seed 213785369 under CC0-1.0. No external
images were imported. Semantic roles 4–6 carry level-12-equivalent material
emission; stems and transparent pixels do not. Reproduce with:

```bash
python3 tools/texture_generator.py --generate --validate --build-atlas --build-items-atlas
```

## Village lifecycle v19 workstations and iron golem

- Logical names: barrel, lectern, cartography_table, brewing_stand, smoker,
  stonecutter, iron_golem.
- Local paths: `assets/textures/generated/`, `assets/models/entities/iron_golem.*`;
  source definitions in `assets/textures/definitions/`.
- Creator/tool: MinecraftC `tools/texture_generator.py` v5 and
  `tools/generate_entity_models.py`; original geometric iron plates, vines and red eyes.
- Creation date: 2026-10-05.
- Seed: 213785369 for textures; model generator's existing deterministic seed.
- Source or reference URLs: none; no downloaded or copied game assets.
- License: original project-generated assets under the repository license.
- Modifications: six workstation patterns/icons; iron golem body, skin,
  idle/walk/hurt/death/melee animations; regenerated semantic atlases.

## Native Nether entities and progression

- Creator/tool: MinecraftC tools/generate_nether_models.py and original native texture recipes.
- Creation date: 2026-10-24.
- Source: original cuboid geometry, generated semantic skins, animations and pixel sprites.
- No downloaded or copied Minecraft assets. Licensed under the repository GPL-3.0-only license.
- Eleven mobs, four projectiles, native materials, equipment, potion bottles and spawn eggs.

## Redstone and slime (2026-11-09)
Original redstone textures and derived inventory icons: tools/redstone_materials.py, CC0-1.0. Original slime model, green skin and animation graph: tools/generate_nether_models.py and the existing original cuboid/glTF writer, CC0-1.0 for the new slime assets. No external or Minecraft asset files were copied.
