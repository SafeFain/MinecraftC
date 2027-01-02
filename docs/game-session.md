# GameSession runtime

[GameSession](../src/app/GameSession.h) owns the local player, selects the
active dimension and coordinates gameplay through world changes. Single
player and LAN hosting share the same simulation. A joining client follows
the [replica path](#replica-lifecycle). The [runtime overview](runtime.md#gamesession)
shows how the application handles play, pause and loading for each role.

## Component map

Start with the owner of the state you need to change. The session supplies
services, short-lived views and callbacks to these components. None holds a
`GameSession` reference.

| Area | Owner | What the session coordinates |
|---|---|---|
| World lifetime | [DimensionManager](../src/app/DimensionManager.h) owns dimension runtimes. [SessionPersistence](../src/app/SessionPersistence.h) owns metadata and the primary store. | Open a world, bind the player, choose a landing and start loading. |
| Time and input | [HostTickScheduler](../src/app/HostTickScheduler.h) tracks time debt, starts, pause, stepping and timing history. [LocalTickInput](../src/app/LocalTickInput.h) buffers actions and movement. | Check terrain before starting and dispatch player and plugin work once. |
| Simulation | [DimensionStepper](../src/app/DimensionStepper.h) retains per-dimension progress. [WorldEffectProcessor](../src/app/WorldEffectProcessor.h) applies piston sweeps, support drops and TNT ignitions. | Supply participants and callbacks for lightning and block transactions. |
| Membership | [HostEventQueue](../src/app/HostEventQueue.h) buffers transport events. [GuestRegistry](../src/app/GuestRegistry.h) owns admitted guests and their profile store. | Admit or remove players and dispatch plugin callbacks in order. |
| Host delivery | [HostReplication](../src/app/HostReplication.h) tracks edits, interests and snapshots. [HostLodScheduler](../src/app/HostLodScheduler.h) schedules distant terrain jobs. | Supply the room transport, dimension lookup and worker pool. |
| Guest delivery | [ReplicaStream](../src/app/ReplicaStream.h) tracks epochs, terrain revisions, transactions, subscriptions and action acknowledgements. | Poll the client, reconcile the player and apply accepted terrain. |
| Inventory | Each authority player has an [InventoryController](../src/app/InventoryController.h) for their window, held items, revisions and workstation previews. | Route local UI actions, guest requests and replica views. |
| Chat and commands | [LanChatService](../src/app/LanChatService.h) validates and delivers messages. [CommandExecutor](../src/app/CommandExecutor.h) executes built-in commands and formats results. | Select the actor and provide operations for rules, mode, teleport and travel. |
| Presentation | [SessionPresentation](../src/app/SessionPresentation.h) keeps suspended views, committed poses, particles and feedback queues. | Bind callbacks and supply the current dimension, listener and stream identity. |
| Saves | [CheckpointPublisher](../src/app/CheckpointPublisher.h) tracks the autosave interval and advances the detached writer. | Finish pending simulation work before asking persistence to capture live state. |

## World lifetime

[GameSessionServices](../src/app/GameSessionServices.h) lets callers inject
workers, LAN transports and dimension or guest factories. Borrowed workers
and transports must outlive the session. Factory results transfer to the
dimension manager or guest registry.

1. **Open.** [`startWorld`](../src/app/GameSessionLoading.cpp) opens the store,
   selects the saved dimension and restores the player and window.
   The manager creates the Overworld runtime at construction. `ensure` prepares
   other dimensions on demand. `find` only looks them up.
2. **Load.** Each [DimensionSimulation](../src/app/DimensionSimulation.h) keeps
   its world, entities, presenter, weather, daylight and tick count. The
   Overworld uses the primary store. Other persistent dimensions own separate
   stores and share model assets with the Overworld. The [loading gate](runtime.md#opening-a-world)
   checks terrain, lighting, meshes and initial LOD coverage.
3. **Travel.** [`enterDimension`](../src/app/GameSessionDimension.cpp) takes a
   validated landing, closes the local window, saves the source state and
   rebinds the player. It resets the scheduler, input, dimension progress and
   presentation for loading. Other occupied dimensions can keep advancing.
4. **Leave.** [`detachSaveStore`](../src/app/GameSessionPersistence.cpp) closes
   both LAN roles. [Dimension teardown](../src/app/DimensionManager.cpp) drains
   world I/O while stores are alive and rebinds the player to the Overworld
   before releasing the other runtimes. Persistence releases the primary store last.

## Host tick

[`updatePlaying`](../src/app/GameSessionUpdate.cpp) separates frame work from
the 20 Hz tick. [Config.h](../src/Config.h) allows four new starts per frame
and sets a default 4 ms soft deadline. A continuation consumes no new start.
Only commit subtracts 50 ms from accumulated time.

| Point in the loop | What runs | What survives a yield |
|---|---|---|
| Before a start | Refresh streaming interests, accept worker results and check required terrain. | Missing terrain retains time debt. Jobs can finish while the clock waits. |
| Once per start | Capture presentation views, run eligible guest plugin commands, dispatch `MC_UPDATE_PRE`, then process local input, sleep, daylight, movement, fishing and guest updates. | The current input batch has already run. Subsequent actions wait for a new tick. |
| Each simulation slice | [Advance participating dimensions](../src/app/DimensionStepper.cpp) in round-robin order. | The stepper stores the next dimension, phase, sampled positions and fluid work count. It borrows player views for one slice only. |
| All dimensions complete | Publish block transactions using the previous tick plus one, then increment each participating clock once. | The next tick starts with fresh phase cursors. |

Within a dimension, the stepper advances entities, weather and lightning,
block entities, interactive blocks, reactions, fluids, random ticks and
environment work in order. Reactions apply piston pushes and support drops
before fluids. The environment phase primes TNT after any weather block
updates. A zero-length slice still attempts one runnable dimension.
Catch-up ticks share the frame's fluid budget.

`commitHostTick` commits scheduler time and the player pose. A portal
transition can end the frame early. The normal path handles guest deaths,
world events and local death, dispatches `MC_UPDATE_POST`, flushes plugin
operations and signals `tickCommitted`. Pending host events or an overdue
save can stop catch-up here. If another tick can start, the host has an
opportunity to send snapshots first.

**Example.** If a tick yields during fluids, the next frame resumes the
remaining fluid work for that dimension when its turn comes.
It skips input and `MC_UPDATE_PRE`. A synchronous command issued in between
calls `finishPendingTick` first. That path runs
the same remaining phases and commit with an unlimited frame budget while
retaining per-tick limits.

## Presentation reads

[GameScenePresenter](../src/app/GameScenePresenter.cpp) owns the camera.
[SessionPresentation](../src/app/SessionPresentation.cpp) supplies data
for drawing while simulation can span frames.

| Reader | During a suspended tick |
|---|---|
| `presentedPlayer()`, `daylightState()`, `weatherState()`, `fishingState()` | Return the copies taken before tick input. `playerState()` still exposes the live player. |
| Entity presenter | Retains presentation state until the scene can capture entities again. |
| Terrain and particles | Rendering uses existing meshes. Particles continue to update per frame. The session does not copy the entire world. |

Commit advances the pose pair used for interpolation. Teleport invalidates
it. The camera can preview queued look input. [LocalTickInput](../src/app/LocalTickInput.cpp)
preserves the orientation at each click, detaches the action batch before
dispatch and consumes movement edges once while retaining held input.

Replica feedback checks dimension and epoch at delivery and applies
owner-specific callbacks only to the intended player. Reset clears queued
effects and poses while keeping callbacks and visual settings. The simulation
applies lightning damage and ignition. Presentation supplies the flash,
particles, sound and rumble.

## LAN host

[`pollLan`](../src/app/GameSessionLan.cpp) continues polling transport while
a tick is suspended. [HostEventQueue](../src/app/HostEventQueue.cpp) defers
dispatch until the next poll between ticks. That poll merges fresh departures
before processing departures, joins and messages in that order. Messages
sort by peer and sequence with stable ordering for ties.

- **Disconnects.** Leaving cancels a pending join and drops that peer's
  queued messages. Each buffered peer has a `Lan::MAX_QUEUED_BYTES` budget
  for records and payloads. Overflow triggers disconnection even on the
  draining poll. The session removes admitted players between ticks.
- **Membership.** [GuestRegistry](../src/app/GuestRegistry.cpp) saves the
  initial profile before join callbacks. Leave callbacks, window cleanup,
  profile capture and dismount precede removal. A plugin fault can discard
  guests without writing profiles. Borrowed references expire on removal.
- **Delivery.** Even an empty ready batch allows snapshot delivery.
  [HostReplication](../src/app/HostReplication.cpp) sends player state,
  entities and chunks in order between ticks. It groups overlapping piston
  edits and records revisions only after sending all transaction parts.
  Recovery requests must match the dimension, epoch and circular interest area.
- **Distant terrain.** [HostLodScheduler](../src/app/HostLodScheduler.cpp)
  rotates through peers with at most two room-wide jobs in flight and eight
  invalidations per poll. Workers use copied edits, generation settings and
  a store path. The main thread checks peer, dimension, epoch, subscription
  and revision before delivery. Closing the room clears jobs and the cursor.

### Chat and command dispatch

| Request | When it runs |
|---|---|
| Guest chat | [LanChatService](../src/app/LanChatService.cpp) accepts a normal message with an empty nickname and supplies the admitted identity. The inbox keeps the newest 100 messages and drains on read. |
| Guest plugin command | [Action admission](../src/app/GameSessionInventory.cpp) uses the guest chat allowance. The bucket holds five tokens and refills at one token per second. At the next input freeze the host rechecks epoch, loading, death and sleep before dispatch. |
| Local built-in command | [`executeCommand`](../src/app/GameSessionCommands.cpp) finishes a suspended tick before borrowing the current runtime. [CommandExecutor](../src/app/CommandExecutor.cpp) rejects replica execution, checks permissions and resolves targets. Multi-player experience point assignments validate all targets before writing. |

The executor uses the feedback rule from before execution. Queries and
feedback toggles remain visible. Travel can change the active dimension,
so each command receives a fresh context.

## Replica lifecycle

The [client](../src/app/GameSessionClient.cpp) opens a stream epoch on
receipt of owner state. Bulk terrain may arrive first on a separate TCP
connection. [ReplicaStream](../src/app/ReplicaStream.cpp) checks the prefix
and holds future packets within byte and message limits. The client can
apply two current terrain packets per poll. A missing revision allows a
full chunk request. Only a successful send marks recovery pending.

Travel clears old actions, incomplete transactions, terrain revisions,
recovery requests, LOD subscriptions and the entity clock. Action sequence
numbers continue across travel because the host tracks acknowledgements for
the connection. Reconnecting resets the sequence and both queues.

## Inventory windows

[InventoryController](../src/app/InventoryController.cpp) borrows a player
and dimension for each authoritative operation. Revisions cover storage,
held items, equipment, experience and workstation state. Local window
operations finish a suspended host tick before mutation. A guest sees the
last server view and queues actions through `ReplicaStream`. The queue holds at most 32 actions,
with only one awaiting acknowledgement at a time. The next send uses the
latest window ID and inventory revision. Trades retain the quoted offer revision.

## Checkpoint capture and publication

1. **Schedule.** [CheckpointPublisher](../src/app/CheckpointPublisher.cpp)
   retains an overdue autosave after 30 seconds of accumulated play time.
   During a suspended tick the session can advance an older writer while a
   new capture waits.
2. **Capture.** [`captureSave`](../src/app/GameSessionPersistence.cpp)
   finishes the older writer and any pending tick, then rechecks the store,
   plugin status and entity transfer journal. [SessionPersistence](../src/app/SessionPersistence.cpp)
   flushes every initialized dimension. [WorldEffectProcessor](../src/app/WorldEffectProcessor.cpp)
   flushes deferred edits, reactions and ignitions before entity writes.
   The save path includes loading occupants even when a normal slice excludes them.
3. **Publish.** The checkpoint copies the cursor, nine crafting slots and two
   workstation inputs. Later window changes cannot alter the captured data.
   The detached writer stages one partition per step and retains its cursor
   on failure. For autosaves with more than eight partitions, the first
   advance starts one background job to stage, verify and publish the batch.
   Later frames poll for completion. A direct write to a captured partition
   drains the older snapshot first so a late rename cannot undo an eviction.
   Guest profiles are saved separately through the registry.
   `saveNow` drains the writer before returning on success.

See [persistence and recovery](runtime.md#edits-workers-and-persistence) for
manifest publication and the separate transfer and piston journals.

## Build and regression coverage

[Production and test targets](../cmake/MinecraftCTargets.cmake) share
`minecraftc_session_ticks` for scheduling, input and checkpoint publication,
and `minecraftc_session_lan` for the host queue and replica stream. Components
using live simulations compile into each session target.
[Header boundaries](../cmake/MinecraftCBoundaries.cmake) restrict direct
includes to declared consumers and focused tests.

Run the [tick](../tests/SessionTickTests.cpp), [queue](../tests/HostEventQueueTests.cpp),
[replica](../tests/ReplicaStreamTests.cpp) and [host component](../tests/SessionHostTests.h)
tests from the repository root with a Release build.

```sh
ctest --test-dir build-local -C Release --output-on-failure -R '^(session_tick_scheduling_and_input|lan_host_event_queue|lan_replica_stream_lifecycle|session_host_ownership_and_effects)$'
```

| Scenario | CTest names |
|---|---|
| Chat identity and throttling, command selectors, tick completion, snapshots and event filtering | `session_host_ownership_and_effects`, `game_session_flow`, `lan_game_replica` |
| Admission, rejoin, LOD cancellation, held items, sparse dimensions, checkpoint isolation and one-time effects | `session_host_ownership_and_effects`, `lan_gameplay_authority`, `redstone_lan_atomic_motion` |
| Travel with unacknowledged actions, early and stale packets, reconnect and LOD | `lan_replica_stream_lifecycle`, `lan_game_replica`, `lan_lod_subscription_replacement` |
| Publication failure, retry, synchronous drain and reload | `session_tick_scheduling_and_input`, `game_session_flow`, `survival_progression_persistence_and_recovery` |
| Three occupied dimensions, zero-slice replay, travel and plugin order | `lan_multiplayer_simulation`, `gamerule_integration`, `nether_native_session_portals_and_anchors`, `plugin_game_session_integration` |

See [test execution](testing.md) and [module checks](modularization.md).
