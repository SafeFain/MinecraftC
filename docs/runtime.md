# Runtime architecture

A rendered frame, a simulation tick and a worker completion advance independently.
For example, the loading screen can draw while chunk jobs finish, and a busy
redstone circuit can take several frames to finish one tick. The host publishes
completed gameplay state at tick boundaries.

## From launch to the main menu

1. [SDL callbacks](../src/platform/sdl/SdlMain.cpp) pass lifecycle and input events
   to `ApplicationHost`. [The entry point](../src/main.cpp) handles version and
   help requests before resolving paths. Renderer demos have separate hosts.
2. [Application](../src/app/Application.cpp) opens the window and starts Vulkan
   presentation. A surface with zero extent defers swapchain creation.
   Minimizing pauses the island animation. The first successful startup frame
   precedes plugin registration.
3. Registration runs on the main thread. The loader can yield at definition
   boundaries to pump window events and redraw the island. Frozen registries
   supply materials and models to the following stages. Changing the enabled
   set requires a restart. See [package loading](plugins.md).
4. Atlas preparation, entity models, scene, optional audio, UI and menu setup
   follow in order. Normal input routing starts after the animation completes
   and the first normal frame is presented. A graphics reset recreates renderer,
   model and UI resources through the application.

The window, clipboard, storage and audio adapters live under `src/platform/sdl/`.
Platform paths and sockets live under `src/platform/native/`. Use
[RuntimePaths](../src/core/Platform.h) for writable data and the asset store
for packaged resources. See [path lookup](building.md#assets-and-user-data).

## Opening a world

[DimensionSimulation](../src/app/DimensionSimulation.cpp) constructs one
[WorldRuntime](../src/world/WorldRuntime.h) per dimension at a stable address.
The runtime owns its [World](../src/world/World.h) privately. Player and entity
simulation borrow distinct interfaces. Entity rendering receives a light sampler.
The game session exposes read-only scene and diagnostics views.
See the [migration table](world-libraries.md#migrating-callers) for write operations.

[GameSessionLoading.cpp](../src/app/GameSessionLoading.cpp) coordinates loading.
[Interest selection](../src/world/ChunkInterests.cpp) prioritizes nearby requests.
[Cache I/O](../src/world/ChunkCache.cpp) and [generation](../src/world/ChunkGeneration.cpp)
have separate in-flight limits. [ChunkStreamer](../src/world/ChunkStreamer.cpp)
installs completions under the main-thread budget. A world switch waits for its
own task groups and drains outstanding cache writes while the old store is alive.

[LOD selection](../src/world/LodSelection.cpp) retains fallback coverage until
near meshes are ready. [Requests](../src/world/LodRequests.cpp) combine cached
tiles, sampled columns and exact refinements on workers.
[Residency](../src/world/LodResidency.cpp) checks the epoch and source revision
before accepting results. GPU upload and release stay on the render thread.

| Stage | Work that can proceed | What the player sees |
|---|---|---|
| Generation or load | Read compatible base chunks or generate terrain, apply persistent changes and hand completed blocks to the owner. New worlds persist spawn chunks and validate the landing. | The first bar measures the selected chunks. A corrected spawn can move the streaming center. |
| Preparation | Reconcile lighting, build CPU meshes, upload current revisions and drain completed work from the previous area. | The near terrain bar can continue after generation reaches 100%. |
| Distant terrain | Build initial coverage in parallel with preparation when LOD is enabled. | The third bar waits for coverage. Exact extraction and refinement can continue in play. |

For local play the final gate checks the streaming target, nonempty completed
chunk progress, idle workers and LOD coverage. A LAN host can still have guest
jobs in flight. A joining client needs authoritative terrain before it can
finish loading. The session dispatches `MC_WORLD_READY` when the gate opens.

Rendering and simulation select separate chunk sets. A small view distance
can leave the default eight-chunk simulation radius larger than the view.
During a single-player load the host can start preparing that extra area
while visible meshes finish. In motion it can prefetch the next leading edge.
Prefetch does not activate a future tick. Far terrain and the cloud grid
have their own distance and resolution policies.

## One gameplay frame

[GameFlowController](../src/app/GameFlowController.cpp) handles transitions.
The application routes input by context, advances session or loading work,
submits the world through `GameScenePresenter`, draws `GameUiController`,
presents and applies the frame limiter. Opening a local pause screen stops
ordinary single-player simulation. Hosting keeps the room running.

## GameSession

[GameSession](../src/app/GameSession.h) connects input, simulation, networking
and persistence. [Application::updateFrameState](../src/app/Application.cpp)
polls LAN first, drains chat and handles connection or dimension changes.
The next step depends on the local role.

| Role | During play | During pause or loading |
|---|---|---|
| Single player | `updatePlaying` drives the authoritative host tick. | Pause stops gameplay. `advanceLoading` prepares the selected world or dimension. |
| LAN host | The same tick advances the local player and admitted guests across occupied dimensions. | The room keeps running with local control disabled. Loading can progress in the same frame. |
| LAN guest | Local input predicts movement. `updateReplica` presents the reconciled state. | A paused guest still updates its replica. Loading waits for world information, owner state and authoritative terrain. |

[GameSessionServices](../src/app/GameSessionServices.h) can supply a worker
pool, transports and factories. Borrowed services must outlive the session.
[DimensionManager](../src/app/DimensionManager.h) owns each prepared
[DimensionSimulation](../src/app/DimensionSimulation.h) and its world, entities,
presenter and clocks. [SessionPersistence](../src/app/SessionPersistence.h)
owns the primary store and metadata. See the [component map](game-session.md#component-map)
for the other session components and their responsibilities.

### Host tick and continuation

[HostTickScheduler](../src/app/HostTickScheduler.cpp) accumulates elapsed
nanoseconds. At 20 Hz the host can start up to four ticks per frame. The
default 4 ms soft deadline and fluid budget are shared across that frame's
work. See [Config.h](../src/Config.h) and the [host loop](../src/app/GameSessionUpdate.cpp).

1. **Prepare terrain.** Process worker results and check the required chunks
   for occupied dimensions. If terrain is missing, keep the elapsed time and
   retry preparation before starting the tick.
2. **Start once.** Save the presentation views, recheck queued guest plugin
   commands and dispatch `MC_UPDATE_PRE`. Apply local input, sleep decisions,
   daylight, movement, fishing and guest updates.
3. **Advance dimensions.** [DimensionStepper](../src/app/DimensionStepper.cpp)
   retains the phase and work cursors when a slice ends. A continuation
   resumes here without consuming a new start or replaying input.
4. **Commit once.** After every participant finishes its writes, publish block
   transactions and increment each participating clock. `commitHostTick`
   accounts for elapsed time, commits the player pose and checks portals.
   On the normal path it processes deaths and effects, dispatches
   `MC_UPDATE_POST` and flushes plugin operations.

An overdue save or buffered host events can end catch-up after a commit.
The [tick walkthrough](game-session.md#host-tick) explains which operations
can run during a continuation and when a synchronous command or save must wait.

### Presentation and LAN replication

[GameScenePresenter](../src/app/GameScenePresenter.cpp) owns the camera.
While a tick is suspended, [SessionPresentation](../src/app/SessionPresentation.h)
supplies saved player, daylight, weather and fishing views. Entity capture
waits for completion. Terrain rendering uses existing meshes. See
[presentation reads](game-session.md#presentation-reads) for the distinction
between `presentedPlayer()` and `playerState()`.

The [LAN host](game-session.md#lan-host) buffers incoming gameplay packets
during a suspended tick. Between ticks it can send player, entity and terrain updates.
The [replica](game-session.md#replica-lifecycle) reconciles host snapshots,
checks stream epochs and builds local lighting and meshes. The host decides
inventory transactions, entity behavior and block writes. See
[LAN replication](lan-multiplayer.md#what-the-host-replicates).

## Edits, workers and persistence

- Use a [block edit batch](block-updates.md#batch-writes) for related world
  changes. Validate reservations before exposing any writes. Publish final
  states before notifying neighbors, relighting and replicating the edit.
- Workers generate blocks, prepare mesh data and perform bounded
  [read-only work](block-updates.md#read-only-work). Results retain their
  ordering and revision information. The owner rejects stale results and
  handles GPU uploads and retirement.
- [SessionPersistence](../src/app/SessionPersistence.cpp) owns the main store
  and captures metadata and per-dimension partitions. Its
  [CheckpointPublisher](../src/app/CheckpointPublisher.cpp) schedules an
  autosave after 30 seconds of accumulated play time. Capture waits for a
  completed tick. Immutable partition data can continue publishing while
  later ticks run. A synchronous save finishes outstanding
  publication.
  See [checkpoint capture and publication](game-session.md#checkpoint-capture-and-publication).
- [Simulation checkpoints](../src/game/SimulationCheckpoint.h) stage partition
  files and publish a manifest. Recovery verifies the set before finishing
  renames. Piston motion and cross-dimension entity transfers use separate
  journals. [Plugin recovery](plugins.md#saves-and-limits) instead converts a
  reviewed world copy. It cannot migrate an unsupported world format.

## Locating renderer and performance work

The [Vulkan backend](../src/renderer/backend/vulkan) owns device objects.
Public render and UI contracts pass typed handles. `VulkanFramePreparation.cpp`
prepares upload and draw buffers. `VulkanScenePass.cpp` records scene work,
`VulkanVoxelGI.cpp` handles clipmaps, `VulkanPostProcess.cpp` handles post
effects and `VulkanGlass.cpp` prepares menu backdrops. `VulkanFrame.cpp`
coordinates swapchain, recording, timestamps and presentation.

| Symptom | First observation | Follow-up |
|---|---|---|
| Flight stalls at chunk boundaries | Compare `Waiting for terrain` with `Tick debt`. | Trace `stream.request`, `stream.commit`, `stream.lighting` and `population.initial`. |
| An update appears delayed | Compare effective TPS, MSPT and continuations on F3. | Use [F8/F9 filters and pressure export](block-updates.md#simulation-diagnostics) to distinguish a boundary wait from overdue work. |
| Slow frames with stable ticks | Compare limiter, CPU submission, fence and GPU times. | Match submission IDs and inspect [GI phases](gi-performance.md) or LOD draw counts. |

Use [performance captures](performance.md) for the complete workflow and
[test contracts](testing.md) for reproducible correctness checks.
