# Development

Run commands from the repository root. See [building](building.md) for platform
prerequisites and [testing](testing.md) for test selection and failure triage.
The [local task workflow](task-workflow.md) uses ignored workspace files.
A clean checkout can build and run CTest without those files.

Write all project documentation, task records, commit subjects and bodies,
pull request titles and descriptions, review comments and release notes in English.

For the ordering of startup, world loading, gameplay frames and saves,
start with [runtime architecture](runtime.md).

## Source map

| Area | Entry points |
|---|---|
| Application/session | `src/app/`, `src/main.cpp` |
| Terrain, streaming, meshing | `src/world/`, `src/threading/` |
| Gameplay and persistence | `src/game/`, `src/player/`, `src/entity/` |
| Plugins and public SDK | `src/plugins/`, `sdk/minecraftc/`, [authoring guide](plugin-development.md) |
| LAN protocol and profiles | `src/network/`, `src/app/GameSessionLan*.cpp`, `GameSessionClient.cpp`, `HostEventQueue.cpp`, `ReplicaStream.cpp` |
| Fixed ticks and persistence | [Session components](game-session.md), `GameSessionUpdate.cpp`, `GameSessionPersistence.cpp`, [block updates](block-updates.md) |
| Models and poses | `src/model/`, `src/entity/EntityModelRegistry.cpp`, `src/player/PlayerRenderer.cpp` |
| Capture and diagnostics | `src/debug/Performance*.h`, `src/app/Application.cpp`, [profiling](performance.md) |
| Audio | `src/audio/`, `src/platform/sdl/`, [playlists](../assets/audio/README.md) |
| Renderer | `src/renderer/`, `src/renderer/backend/vulkan/` |
| Platform adapters | `src/platform/sdl/`, `src/platform/native/` |
| UI and localization | `src/ui/`, `assets/lang/` |
| Assets and tools | [asset pipeline](../ASSET_PIPELINE.md), `tools/` |

## Registering sources and tests

| Change | Where to register it |
|---|---|
| Shared world simulation, terrain or runtime source | [WorldSources.cmake](../cmake/WorldSources.cmake), shared by the game and [standalone world libraries](world-libraries.md) |
| Other production source | Owning target in [MinecraftCTargets.cmake](../cmake/MinecraftCTargets.cmake) or the application entry list in [CMakeLists.txt](../CMakeLists.txt) |
| Protected header | Owning target and permitted includers in [MinecraftCBoundaries.cmake](../cmake/MinecraftCBoundaries.cmake) |
| Regression test | [MinecraftCTests.cmake](../cmake/MinecraftCTests.cmake) for the game or [MinecraftCWorld.cmake](../cmake/MinecraftCWorld.cmake) for the standalone build |

Reconfigure after changing CMake inputs or source discovery. The
`module_dependency_boundaries` test checks source and header ownership, target
dependency direction and header consumers. See [module boundaries](modularization.md).

## Implementation rules

- Follow the surrounding C++20 style. Match `class` and `struct` forward declarations
  to definitions to avoid MSVC C4099 and cross-translation-unit link failures.
  Use RAII for threads and GPU resources. Route diagnostics through logging.
- Keep global tuning values in [Config.h](../src/Config.h) and generation-specific
  constants with the algorithm they version. Explain invariants in comments.
- Keep public interfaces backend-neutral. The [API boundary check](../tools/check_api_boundaries.py)
  confines SDL to `src/platform/sdl/`, native OS calls to `src/platform/native/`
  and Vulkan to `src/renderer/backend/vulkan/` plus surface integration in
  `src/platform/sdl/SdlWindow.cpp`. OpenGL, GLES and GLAD are forbidden.
- Workers build CPU meshes. Only the main/render thread uploads or releases GPU
  resources. [ChunkMesh::adoptCpuGeometry](../src/world/ChunkMesh.h) transfers
  geometry and all opaque, translucent and shadow ranges while the renderer
  retains ownership of GPU handles. Reject stale revisions before upload.
- Preserve serialized [BlockId](../src/world/Block.h) values. Append new IDs
  immediately before `COUNT`. Storage and seeded generation have independent
  compatibility checks. Record a generation-version decision for every change
  to seeded output and update determinism tests.

## Keeping contracts in sync

| When changing | Review together |
|---|---|
| World storage and generation | `GameRules.h`, `WorldGenContext.h`, [format table](saves-and-commands.md#compatibility-and-recovery), partition and cache compatibility |
| LAN replication | `Protocol.h`, `EntityProtocol.cpp`, `PlayerProfile.cpp`, [admission](lan-multiplayer.md) and independent identity reads |
| Gameplay plugin APIs | `sdk/minecraftc/`, [extension versions](plugin-development.md#negotiate-extensions), registration rollback, fingerprints and examples |
| Assets or a direct dependency | [Asset sources](../ASSET_SOURCES.md), [licenses and About](licenses.md#checking-the-inventory), mobile and desktop packaging |

## Validation and tools

Use focused checks locally. The required [PR workflow](../.github/workflows/cross-platform.yml)
runs the full desktop suite including Vulkan on Linux and tests the standalone
world libraries. The routine [version bump](releasing.md) alone does not require
a full local build or test run.

For code changes, [configure](building.md) a new tree or refresh changed CMake
inputs. Build the affected production and test targets. Select [CTest scenarios](testing.md#finding-a-focused-scenario)
for the changed behavior and its consumers, including relevant slow tests.
For shared interfaces, include integration and boundary checks. Expand coverage
if failures suggest a wider impact. Run the full suite locally when requested,
when the impact cannot be bounded or when code changes lack full PR CI coverage.

| Change | Additional checks |
|---|---|
| World generation | Same-seed determinism, variation across seeds, negative coordinates and region/singleton equivalence across boundaries |
| Renderer | Check index ranges through upload and match `MeshVertex` fields, Vulkan vertex attributes and shader inputs. Regenerate and check SPIR-V after GLSL edits. |
| Renderer or UI | Start the game with Vulkan on a real or virtual display when available. |
| Documentation only | Check changed links, commands and claims against the repository. Inspect ignored files separately. No game build or CTest is required for prose alone. |

Run `git diff --check`. Report which checks ran and why, their results, warnings,
skips, exclusions and coverage left to CI. Keep unverified CI results explicit.

### Optional terrain tools (single-config build)

```sh
# seed originX originZ pixelSize blockStep outputPrefix
./build-local/terrain_preview 1234567890 -2048 -2048 512 8 terrain-preview
./build-local/terrain_benchmark 1592615476 9
```

### Vulkan checks

The default desktop CTest suite includes CPU, LAN and Vulkan regressions; LAN
tests require local loopback/multicast access. Existing build caches that disabled
GPU checks can enable them with:

```bash
cmake -S . -B build-local -DMINECRAFTC_VULKAN_TESTS=ON
cmake --build build-local --config Release -j2
ctest --test-dir build-local -C Release -L vulkan --output-on-failure
```

Readbacks cover GI, model fog and UV sampling, equipment, redstone, Natural Pixels,
plugin rendering and Heaven on a Vulkan device. They use
an existing display, or Xvfb on headless Linux. Set `MINECRAFTC_TEST_XVFB=1` to
force Xvfb when the inherited display is unavailable. A missing display and
missing Xvfb produce an explicit skip; scene failures and Vulkan validation
errors fail the test. Installed Khronos validation layers are enabled on Linux.
The registered scenes run serially with bounded timeouts. Set
`-DMINECRAFTC_VULKAN_TESTS=OFF` for an explicitly CPU-only run; report that GPU
coverage was excluded. Linux CI provisions Xvfb/Lavapipe for GPU checks, while
the Windows/macOS CI jobs explicitly select CPU/package checks. See
[test contracts and labels](testing.md) for fast/slow subsets and failure triage.

For GI frame-time measurements and fixed-exposure visual comparisons, see
[GI benchmark and validation](gi-performance.md).

Regenerate Vulkan shaders after editing their GLSL sources:

```bash
python3 tools/vulkan_shaders.py --root . --generate
python3 tools/vulkan_shaders.py --root . --check
```

### Assets and releases

Texture definitions live in `assets/textures/definitions/`. See
[ASSET_PIPELINE.md](../ASSET_PIPELINE.md) for atlas generation and material
authoring. Entity model sources and regeneration instructions are documented in
[assets/models/entities/README.md](../assets/models/entities/README.md).

For a normal application version bump, change only [VERSION](../VERSION).
Version and publishing rules live in [releasing.md](releasing.md).
