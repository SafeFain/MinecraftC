# Development

Follow the architecture boundaries and checks below, together with the
[task workflow](task-workflow.md). See [building](building.md)
for platform prerequisites; run commands from the repository root.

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

Register each new production implementation in its owning target in
`cmake/MinecraftCTargets.cmake` or the application entry list in `CMakeLists.txt`.
Test targets are declared in `cmake/MinecraftCTests.cmake`. Reconfigure after
changing those lists. To protect a header, list it in its owning target and
declare its permitted includers in
[MinecraftCBoundaries.cmake](../cmake/MinecraftCBoundaries.cmake). The
`module_dependency_boundaries` test checks source and header ownership, target
dependency direction, and header consumers. See the
[module boundaries and named-module builds](modularization.md).

Keep SDL, native OS and Vulkan APIs inside their existing adapters. Public
gameplay, UI and rendering contracts stay backend-neutral. GPU resources
belong to the main/render thread. Preserve serialized IDs and generation
determinism.

## Keeping contracts in sync

| When changing | Review together |
|---|---|
| World storage and generation | `GameRules.h`, `WorldGenContext.h`, [format table](saves-and-commands.md#compatibility-and-recovery), partition and cache compatibility |
| LAN replication | `Protocol.h`, `EntityProtocol.cpp`, `PlayerProfile.cpp`, [admission](lan-multiplayer.md) and independent identity reads |
| Gameplay plugin APIs | `sdk/minecraftc/`, [extension versions](plugin-development.md#negotiate-extensions), registration rollback, fingerprints and examples |
| Assets or a direct dependency | [Asset sources](../ASSET_SOURCES.md), [licenses and About](licenses.md#checking-the-inventory), mobile and desktop packaging |

## Validation and tools

```bash
ctest --test-dir build-local --output-on-failure
git diff --check
# seed originX originZ pixelSize blockStep outputPrefix
./build-local/terrain_preview 1234567890 -2048 -2048 512 8 terrain-preview
./build-local/terrain_benchmark 1592615476 9
```

The default desktop CTest suite includes CPU, LAN and Vulkan regressions; LAN
tests require local loopback/multicast access. Existing build caches that disabled
GPU checks can enable them with:

```bash
cmake -S . -B build-local -DMINECRAFTC_VULKAN_TESTS=ON
cmake --build build-local -j2
ctest --test-dir build-local -L vulkan --output-on-failure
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

Texture definitions live in `assets/textures/definitions/`. See
[ASSET_PIPELINE.md](../ASSET_PIPELINE.md) for atlas generation and material
authoring. Entity model sources and regeneration instructions are documented in
[assets/models/entities/README.md](../assets/models/entities/README.md).

Use `ctest --test-dir build-local -C Release --output-on-failure` with Visual Studio.
A normal code change requires affected builds and the complete CTest suite;
renderer/UI changes additionally require real Vulkan startup where a display is
available. Generation changes require seed variation, determinism, negative
coordinates and region/singleton equivalence. Report warnings and unrun checks.
Version and publishing rules live in [releasing.md](releasing.md).
