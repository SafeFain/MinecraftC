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

Without a storage backend, block overrides, container contents and scheduled
block ticks survive chunk eviction in memory until the world is reset or
destroyed. Flushing an autosave acknowledges queued changes in memory only.
Attach storage before editing if the changes must survive a restart.
Synchronous generation registers structure containers with their loot metadata.
Revisiting a column preserves emptied chests and player replacements.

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
`terrain.saves.beginModifiedChunkAutosave()` to queue dirty chunks, then drive
`terrain.saves.flushModifiedChunks()` to completion before changing the seed, detaching
storage or shutting down. On durable read failure, stop loading that world. Explicit recovery
belongs to the client.

## Migrating callers

A standalone simulation owns a `World`. A client dimension owns a
`WorldRuntime`, which privately owns its simulation. The runtime cannot be
converted to `World&`. Select the smallest interface needed by the caller.

| Former runtime access | Current contract |
|---|---|
| `World&` in actor and scene code | Borrow `IPlayerWorld`, `IEntityWorld`, `IEnvironmentView`, `IWorldScene`, `IWorldDiagnostics` or `ILightSampler`. |
| `getChunk`, synchronous generation or forced unload | Use `terrain.streaming` to request a window. Query `findResidentChunk` for a borrowed const column or `IBlockView::getLoadedBlock` for an optional voxel. Missing data differs from air. |
| `tickInteractiveBlocks`, `tickFluids`, tick setup | Use `terrain.ticks`. Keep the current phase on a budget yield. |
| Mutable entity pointers and edit batches | Read the const block entity, validate the window, then use `terrain.edits.commitContainer` with a copy. Use `terrain.edits.beginBlockEditBatch` for grouped writes. |
| Saves and effect drains | Use `terrain.saves` for dirty partitions and `terrain.effects` for drops, sounds, ignitions and piston sweeps. |
| Landing, host subscriptions and LOD corrections | Borrow `ILandingView` with a streaming handle, `ITransactionSource` or `IOverrideSource`. Copy data before queuing worker jobs. |
| Mesh and replica state | Submit mesh work through `terrain.presentation`. Install validated columns and motions through `terrain.replication`. |

Commit edit batches while their owner is alive. Reopening the world or
switching replica authority invalidates outstanding batches, even if the same
coordinates are resident again. Mutation notifications follow write order.
Edits started inside a notification append their notifications after those
already queued.

Borrowed views expire with the dimension. Reacquire resident pointers after
streaming or a reset. The mesh pipeline owns the double buffers per residency.
Pass the same frozen content to storage and runtime. Resolve shapes, material
indices and block behavior against `terrain.registry()` when handling a
world-local ID. Two snapshots may assign different meanings to the same ID.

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
