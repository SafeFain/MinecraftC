# GameSession responsibilities

[GameSession](../src/app/GameSession.h) coordinates world lifetime, local play,
host authority and LAN replicas. Its public API remains unchanged. The components below take the data they need for each
operation. None holds a session reference.

## Implemented boundaries

Production and test sessions share two libraries. `minecraftc_session_ticks`
depends on core input and GLM. `minecraftc_session_lan` uses the event types
and byte limit from `minecraftc_network`. Components that use live simulations compile
with each session target so they use the same implementation as their callers.
[CMake](../cmake/MinecraftCBoundaries.cmake) limits direct includes of each
header to its declared consumers and focused tests.

| Owner | Responsibilities | Boundary with the session |
|---|---|---|
| [HostTickScheduler](../src/app/HostTickScheduler.h) | Elapsed time, per-frame start limit, pause and step, suspended state, commit history and timing CSV | The session supplies elapsed time and work durations. Terrain readiness controls when a start is consumed. Only a completed tick pays down debt. |
| [LocalTickInput](../src/app/LocalTickInput.h) | Orientation preview, ordered actions and accumulated movement | The session routes replica input separately, dispatches the detached action batch and consumes movement edges once per new tick. |
| [HostEventQueue](../src/app/HostEventQueue.h) | Deferred joins and departures, stable message order and per-peer byte accounting | The session supplies tick, connection and admission state. It disconnects peers over budget and applies a ready batch at a tick boundary. |
| [ReplicaStream](../src/app/ReplicaStream.h) | Terrain epochs, revisions, recovery, transaction assembly, LOD subscriptions, entity ordering and pending actions | The session owns sockets, applies accepted updates to the world and refreshes the inventory view. |
| [CheckpointPublisher](../src/app/CheckpointPublisher.h) | Autosave interval and incremental writer | SessionPersistence checks the store and captures immutable partitions after the session finishes pending simulation work. |
| [DimensionStepper](../src/app/DimensionStepper.h) | Round-robin cursor, simulation phases, fluid budgets and commit across participating dimensions | The session supplies player views, world rules and callbacks for lightning and block transactions. |
| [GuestRegistry](../src/app/GuestRegistry.h) | Admitted players, profile store, membership order, beds, command targets and roster | The session supplies the world, creates the runtime and dispatches plugin callbacks while the guest is registered. |
| [HostReplication](../src/app/HostReplication.h) | Block journal, recovery, terrain interests, transactions, player and entity snapshots | The session supplies the transport, registry, read-only rules, and dimension lookup. Each guest window supplies its own authoritative view. |
| [WorldEffectProcessor](../src/app/WorldEffectProcessor.h) | Piston sweeps, support drops and TNT ignitions | The tick and save paths select participants and decide when to drain the queues. |
| [HostLodScheduler](../src/app/HostLodScheduler.h) | Tile request validation, fair scheduling, invalidations and async results | The session polls the scheduler with the room transport and worker pool. Guest subscriptions retain their own revisions. |
| [InventoryController](../src/app/InventoryController.h) | One player's authoritative window, held items, transaction checks, workstation previews and close handling | The session routes local and remote actions and retains the replica view. |
| [DimensionManager](../src/app/DimensionManager.h) | Simulation ownership, ordered lookup, lazy initialization, model sharing, landing checks and teardown | The session selects the active dimension, binds the local player and registers new worlds with the host. |
| [SessionPersistence](../src/app/SessionPersistence.h) | Primary store, metadata, save eligibility, checkpoint capture, profile saves and publication | The session supplies a committed player snapshot, dimension occupants and error callbacks. |
| [LanChatService](../src/app/LanChatService.h) | Sender validation, rate limits, membership messages, delivery and inbox | The session provides transport and guest membership. Each admitted guest retains one allowance across chat and plugin commands. |
| [CommandExecutor](../src/app/CommandExecutor.h) | Built-in command policy, selectors, mutations, logging and localized results | The session finishes pending ticks and supplies the active runtime and operations for persistence, teleport and travel. |
| [SessionPresentation](../src/app/SessionPresentation.h) | Suspended views, pose interpolation, particles, lightning and local or replicated feedback | The session supplies simulation data, accepted events and callback bindings. Gameplay remains authoritative in the simulation. |
| [GameSession](../src/app/GameSessionUpdate.cpp) | Terrain preparation, player and plugin calls and host commit | A continuation skips input dispatch. Normal play and synchronous saves both reach `commitHostTick` after all active dimensions finish. |

### Stage 1. Tick scheduling and input

The focused [tests](../tests/SessionTickTests.cpp) use synthetic times and
input. They cover pause during continuation, debt saturation, the start budget,
history wrap, click orientation and movement between ticks. Run them with
`ctest --test-dir build-local -C Release -R session_tick_scheduling_and_input --output-on-failure`.

### Stage 2. LAN host events

[pollLan](../src/app/GameSessionLan.cpp) keeps polling during a suspended tick.
The queue returns no batch until the tick finishes. Pending events stop catch-up
after commit so the next poll can merge fresh departures before dispatch.
Leaving cancels a pending join and discards that peer's messages. Only an
admitted player needs removal. The session handles departures, then joins,
then messages sorted by peer and sequence, preserving ties in arrival order.
An empty ready batch still allows outgoing snapshots.

While buffering, each peer has a separate `Lan::MAX_QUEUED_BYTES` budget
covering received records and payloads. Overflow discards that peer's buffered
input even if it occurs on the draining poll. The session disconnects the
peer immediately and removes the player at a safe boundary. Draining or
closing the room clears the accounting.

Run the [queue tests](../tests/HostEventQueueTests.cpp) and LAN integration
scenarios together with
`ctest --test-dir build-local -C Release -R 'lan_host_event_queue|lan_multiplayer_simulation|lan_gameplay_authority|redstone_lan_atomic_motion' --output-on-failure`.

### Stage 3. Replica lifecycle

The [client](../src/app/GameSessionClient.cpp) opens an epoch when it receives
the owner state. Bulk terrain can arrive first on the other TCP connection.
The stream checks the prefix on arrival and holds future packets within the
existing queue limits. Each poll can apply two current packets. A revision gap
makes the chunk eligible for a full snapshot. Only a successful send marks
a recovery request as pending.

Travel clears old operations, incomplete transactions, terrain revisions,
recovery requests, LOD subscriptions and the entity clock. Operation sequence
numbers continue across travel because the host tracks acknowledgements per
connection. Reconnecting resets the sequence and both queues.

### Stage 4. Checkpoint publication

The timer retains an overdue save during a suspended tick. Catch-up yields at
the next commit. The [session](../src/app/GameSessionPersistence.cpp) finishes an
older publication and any pending tick. [Capture](../src/app/SessionPersistence.cpp)
rechecks the store, plugin status
and entity transfer journal. The detached writer stages one partition per step.
A failed step remains pending for retry. A synchronous save drains the writer
before returning. Session teardown prevents pending work from crossing worlds.

### Stage 5. Dimension advancement

The session supplies occupied dimensions in ID order. The stepper borrows their
player views for the slice and keeps sampled positions, phase and work counters
across yields. It gives at least one runnable dimension a turn even with a
zero-length slice. Catch-up ticks share the frame fluid budget. Synchronous
drains use the same phases with an unlimited frame budget and the usual
per-tick limits.

After every participant finishes, the stepper publishes block transactions
and increments each participating clock exactly once. The session then
[commits the host tick](runtime.md#host-tick-and-continuation), including
portal handling, deaths and plugin callbacks.

## Host ownership and world effects

Transport membership and admission are separate. The registry saves an initial
profile before exposing a guest to join callbacks. Leave callbacks, window
cleanup, profile capture and dismount run before removal. A failed plugin
session can discard membership without writing profiles. Borrowed player
references never outlive membership. Iteration follows ascending peer ID and
the LOD cursor wraps at the last admitted peer.

The host observes worlds already open when the room starts and dimensions
created later. Persistent edits also invalidate matching LOD subscriptions.
Routine publication sends player state, entities and chunks in that order
at a completed tick boundary. Recovery requests must match the current
dimension, stream epoch and circular interest area. Travel clears revisions
and subscriptions. The room journal stays available to other peers.

The stepper publishes overlapping piston edits as one transaction group
before advancing the participating clocks. The host records revisions only
after sending all parts. Normal ticks consume piston sweeps and support drops
before fluids, then prime TNT after weather. Save capture flushes deferred
edits first and consumes both queues for each initialized dimension before
flushing entities. A loading guest still occupies the dimension for this
drain, even when excluded from a normal simulation slice.

## Dimension, save and window lifetimes

The primary store lives longer than every dimension. The manager creates
the Overworld first and prepares other simulations on demand. A missing ID
does not create a world during lookup. Ordered iteration skips empty slots.
When leaving, the session closes both LAN roles. The manager drains world I/O
before releasing each dimension store and rebinds the local player to the
Overworld before releasing other worlds.

A local or guest window borrows its player and dimension for each operation.
Revisions cover storage, held items, equipment, experience and workstation
state. A checkpoint copies the cursor, nine crafting slots and two workstation
inputs. Closing a window after capture cannot change the pending publication.
The replica displays the last server view and queues actions through ReplicaStream.

The host schedules at most two tile jobs across the room and sends up to
eight invalidations per poll. Workers use copied edits, generation settings
and a store path. The main thread checks peer, dimension, epoch, subscription
identity and revision before delivery. Closing the room clears pending results
and the scheduling cursor.

## Chat, commands and presentation

The host accepts guest chat only with an empty nickname and a normal message
kind. It attaches the admitted identity before broadcasting. Each connection
can send a burst of five messages and earns one more per second. A guest plugin
command spends the same allowance at admission and runs at the next input
freeze. The inbox keeps the newest 100 messages and drains on read.

A synchronous built-in command finishes the current tick before borrowing
the active dimension and players. Multi-player experience point assignments
validate every target before writing any of them. The executor uses the
feedback rule from before execution and keeps queries and feedback toggles
visible. A new command after travel gets a fresh context.

At tick start the presentation component copies the player, daylight,
weather and fishing line. While simulation is suspended these views retain
the previous state. Only commit advances the pose pair. Teleport invalidates
interpolation. Replica feedback checks dimension, epoch and ownership at
delivery. Reset clears queued effects and transient poses while preserving
the application's callbacks and particle settings. Lightning damage and
ignition stay in simulation.

## Regression coverage

| Scenario | CTest names |
|---|---|
| Chat identity and throttling, command selectors, tick completion, snapshots and event filtering | `session_host_ownership_and_effects`, `game_session_flow`, `lan_game_replica` |
| Admission, rejoin, LOD cancellation, held items, sparse dimensions, checkpoint isolation and one-time effects | [session_host_ownership_and_effects](../tests/SessionHostTests.h), `lan_gameplay_authority`, `redstone_lan_atomic_motion` |
| Travel with unacknowledged actions, early and stale packets, reconnect and LOD | `lan_replica_stream_lifecycle`, `lan_game_replica`, `lan_lod_subscription_replacement` |
| Publication failure, retry, synchronous drain and reload | `session_tick_scheduling_and_input`, `game_session_flow`, `survival_progression_persistence_and_recovery` |
| Three occupied dimensions, zero-slice replay, travel and plugin order | `lan_multiplayer_simulation`, `gamerule_integration`, `nether_native_session_portals_and_anchors`, `plugin_game_session_integration` |

See [test execution](testing.md) and [module checks](modularization.md).
