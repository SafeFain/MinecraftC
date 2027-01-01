# MinecraftC documentation

Start with the [project overview](../README.md). Build commands assume the
repository root. Desktop packages include Markdown guides, SDK headers and
examples. Links into source, test fixtures and CI configuration require a checkout.

## Play and troubleshoot

| I want to… | Where to start |
|---|---|
| Install or build | [Release packages](../packaging/README-release.md) · [Build and run](building.md) · [Android](../android/README.md) · [iOS](../ios/README.md) |
| Build world simulation or read v27 chunk files without the client | [World libraries](world-libraries.md) |
| Change bindings, edit chat or use touch | [Controls and profiles](controls.md) |
| Find a world or diagnose an incompatible save | [Data locations, format table and recovery](saves-and-commands.md) |
| Host a room or rejoin as a guest | [LAN multiplayer](lan-multiplayer.md) |
| Change the world or find a structure | [Commands](saves-and-commands.md#commands) · [Game rules and limitations](game-rules.md) |
| Tune graphics or investigate a hitch | [Lighting, water and quality](visual-quality.md) · [Natural Pixels](natural-pixels.md) · [Performance captures](performance.md) |

## Gameplay

- [Feature reference](project-features.md) covers terrain, survival, combat,
  villages, fishing, controls, menus and generation history.
- [Nether](nether.md) covers portals, respawn anchors and equipment progression.
  [Heaven](project-features.md#heaven-ecology-and-resources-generation-v17--heaven-v9)
  requires the optional [official provider](plugins.md#install-and-enable).
- [Experience](experience.md) explains rewards, orbs and death.
  [Enchanting](enchanting.md) covers tables, anvils, grindstones and Mending.
- [Block updates](block-updates.md) covers support, gravity, fluids and leaf decay.
  [Redstone](redstone.md) covers signal timing, components and pistons.

## Plugins and SDK

1. [Install and manage packages](plugins.md), including Android ZIP approval,
   restarts, world requirements and LAN matching.
2. [Create a content package](content-packages.md) or follow the [developer
   guide](plugin-development.md) for native builds, extension negotiation and examples.
3. Choose the relevant API. See [entities, generation, rendering and shapes](plugin-extensions.md),
   [behaviors, structures, actions and presentation](plugin-capabilities.md) and
   [groups and recipes](plugins.md#item-groups-and-typed-recipes).
4. Check the public headers for exact layouts and versions.
   [C ABI](../sdk/minecraftc/plugin.h) · [Extensions](../sdk/minecraftc/extensions.h) ·
   [Capabilities](../sdk/minecraftc/capabilities.h) · [Recipes](../sdk/minecraftc/recipes.h) ·
   [C++ helpers](../sdk/minecraftc/plugin.hpp)

## Engine and development

- [Runtime architecture](runtime.md) follows startup, loading, fixed ticks,
  persistence and rendering. See [GameSession](game-session.md) for ownership, tick
  continuation, LAN roles, save boundaries and regression tests.
  [Development](development.md) maps code to targets.
- [Module boundaries and optional C++20 modules](modularization.md) ·
  [Test execution and coverage](testing.md) · [Profiling and benchmarks](performance.md)
- [GI measurement](gi-performance.md) · [GI smoke](vulkan-gi-smoke.md) ·
  [Cloud LOD smoke](vulkan-cloud-lod-smoke.md)
- [Build caching and mobile CI](building.md#ci-compilation-cache) ·
  [Versioning and releases](releasing.md) · [Task workflow and pull requests](task-workflow.md)

## Assets and third-party components

- [Asset pipeline](../ASSET_PIPELINE.md) · [Asset sources](../ASSET_SOURCES.md) ·
  [Texture provenance](../assets/textures/LICENSE.md)
- [glTF runtime](gltf-entity-model-engine.md) · [Animation graphs and replication](entity-animation-engine.md) ·
  [Mob assets](../assets/models/entities/README.md) · [Player assets](../assets/models/player/README.md)
- [Music and dimension playlists](../assets/audio/README.md) · [Fonts](../assets/fonts/noto/UPSTREAM.md)
- [Dependencies and licenses](licenses.md) · [MoltenVK provenance](../packaging/MOLTENVK-UPSTREAM.md)
