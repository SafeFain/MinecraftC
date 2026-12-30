# World libraries

Use a separate build tree. The world-only configuration returns before SDL
or Vulkan discovery. It requires CMake 3.28+, a C++20 toolchain, threads and
GLM. Use an installed GLM package or add `-DMINECRAFTC_FETCH_DEPENDENCIES=ON`
for the pinned source build. Python 3.9+ enables the include graph check.

```sh
cmake -S . -B build-world -DMINECRAFTC_WORLD_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-world --config Release -j2
ctest --test-dir build-world -C Release --output-on-failure
```

## Embedding

Link `minecraftc_world_core` for generation, residency, lighting, simulation
and CPU mesh work. Link `minecraftc_world_storage` for `SaveStore` v27 files.
Both use the same data definitions. The two link tests deliberately link
one library each. The client uses the same world source lists and file codec.

1. Before starting workers, optionally publish a `WorldContent` once with
   `installWorldContent`. Use stable namespaced keys, local numeric IDs and
   matching gameplay requirements. The snapshot is process-wide. Use a new
   process for a different registry. Native callbacks and plugin loading
   require the client runtime. With no publication the built-ins are available.
2. Create a thread pool and an optional `IWorldStorage` before creating a
   `World` for each dimension. Bind them with `setThreadPool` and `setSaveStore`,
   then call `resetForNewSeed`. The caller owns both dependencies and must
   keep them alive through world shutdown. A worker session owns its I/O state.
   Return an empty world directory to disable disk caching for memory stores.
3. Drive `update`, `enqueueGeneration` and `processCompletedGenerations`
   on the owner thread. Keep pumping completions during cache reads. Flush
   modified chunks before changing the seed, detaching storage or shutting down.
   A stale generated base can be rebuilt. On a durable read error, stop loading
   that world. Explicit recovery belongs to the client.

The per-dimension `World` wires three owners together. `WorldBlocks` coordinates
edits, transactions, simulation and chunk persistence. `WorldStreaming` schedules
bounded residency work. `WorldPresentation` coordinates mesh and LOD lifetimes.
Use `IPlayerWorld`, `IEntityWorld`, `IBlockView`, `IEnvironmentView` or
`ILightSampler` for consumers. Renderer buffers stay behind `IChunkMeshDevice`.
Retirement saves overrides and block entities before releasing the mesh and
retaining or removing the CPU data. Upload and release run on the render thread.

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
