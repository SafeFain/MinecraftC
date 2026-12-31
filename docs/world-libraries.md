# World libraries

Use a separate build tree. The world-only configuration returns before SDL
or Vulkan discovery. It requires CMake 3.28+, a C++20 toolchain, threads and
GLM. Use an installed GLM package or add `-DMINECRAFTC_FETCH_DEPENDENCIES=ON`
for the pinned source build. Python 3.9+ enables the include graph check.

```sh
cmake -S . -B build-world -DMINECRAFTC_WORLD_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-world --config Release --target world_simulation_tests -j2
ctest --test-dir build-world -C Release -R '^independent_(world_simulation|simulation_includes)$' --output-on-failure
cmake --build build-world --config Release -j2
ctest --test-dir build-world -C Release --output-on-failure
```

## Embedding

The world-only build provides three entry points. All use the same block IDs
and data definitions.

- Link `minecraftc_world_core` and include `world/World.h` for synchronous
  generation, in-memory residency, lighting and simulation. The link test
  `world_simulation_tests` uses no file backend, thread pool or mesh pipeline.
- Link `minecraftc_world_storage` for the v27 `SaveStore` file codec.
- Link `minecraftc_world_runtime` and include `world/WorldRuntime.h` for
  asynchronous streaming, CPU meshes, LOD and replica installation.

A synchronous owner can generate, edit and retire columns directly.

```cpp
World world({}, 42, WorldType::Superflat);
world.generateChunk(-1, 0);
world.setBlock(-1, 240, 8, BlockId::STONE);
world.tickInteractiveBlocks([](const auto&) { return false; });
if (!world.unloadChunk(-1, 0)) {
    // Keep the column while a transaction pins it.
}
```

Use `freezeWorldContent` to validate each standalone content definition.
Keep namespaced keys stable across opens. Explicit snapshots own the
definitions they reference. The default context uses the built-ins in a
standalone build. Native callbacks require the client plugin runtime.

```cpp
auto content = freezeWorldContent(std::move(definitions));
ThreadPool pool(2);
SaveStore files(directory, content);
WorldRuntime terrain(content);
terrain.setThreadPool(&pool);
terrain.streaming.setRenderDistance(4);
terrain.openDimension(&files, seed, WorldType::Normal, DimensionId::Overworld, {});
terrain.streaming.update(position);
terrain.streaming.enqueueGeneration();
terrain.streaming.processCompletedGenerations();
```

Two runtimes may bind the same pool. Each owns its own task groups.
Keep the pool and stores alive through runtime shutdown. Pump generation
and completions on the owner thread while cache reads are pending. Call
`beginModifiedChunkAutosave()` to queue dirty chunks, then drive
`flushModifiedChunks()` to completion before changing the seed, detaching
storage or shutting down. On durable read failure, stop loading that world. Explicit recovery
belongs to the client.

## Migrating callers

Use `World` for the simulation APIs formerly on `WorldBlocks`. Consumers
can borrow `IPlayerWorld`, `IEntityWorld`, `IBlockView`, `IEnvironmentView`
or `ILightSampler`. Access generation and loading progress through
`terrain.streaming`. Use `terrain.presentation` for mesh builds, uploads
and LOD. The LAN adapter submits snapshots, edits and batches through
`terrain.replication`. Session consumers use `IWorldScene` for drawing and
`IWorldDiagnostics` for simulation counters. The mesh pipeline owns the double buffers for each residency.
Retirement saves overrides and block entities before releasing the mesh and
retaining or removing CPU data. Upload and release run on the render thread.

## File interoperability

Build the normal client tests and the world-only tests separately. Pass their
fixture executables to the round-trip check. For single-configuration generators
omit the `Release/` directories. Add `.exe` on Windows.

```sh
python tools/check_world_interop.py build-local/Release/client_world_storage_tests build-world/Release/world_storage_tests
```

The check alternates writers, remaps dynamic IDs and writes back a chest and
a dropped item in chunk (-1, 2). It checks the generated cache, overrides,
timer sequence and cross-chunk piston journal. A rejected read must preserve
every file byte. Each run uses new temporary directories.
