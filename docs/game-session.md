# GameSession responsibilities

[GameSession](../src/app/GameSession.h) coordinates world lifetime, local play,
host authority and LAN replicas. Its public API is unchanged across the five
refactoring stages. The components below take the data they need for each
operation. None holds a session reference.

## Implemented boundaries

Production and test sessions share two libraries. `minecraftc_session_ticks`
depends on core input and GLM. `minecraftc_session_lan` uses the event types
and byte limit from `minecraftc_network`. The dimension stepper compiles with
each session target so it uses the same simulation implementation as its caller.
[CMake](../cmake/MinecraftCBoundaries.cmake) limits direct includes of each
header to its implementation, the session header and the focused tests.

| Owner | Responsibilities | Boundary with the session |
|---|---|---|
| [HostTickScheduler](../src/app/HostTickScheduler.h) | Elapsed time, per-frame start limit, pause and step, suspended state, commit history and timing CSV | The session supplies elapsed time and work durations. Terrain readiness controls when a start is consumed. Only a completed tick pays down debt. |
| [LocalTickInput](../src/app/LocalTickInput.h) | Orientation preview, ordered actions and accumulated movement | The session routes replica input separately, dispatches the detached action batch and consumes movement edges once per new tick. |
| [HostEventQueue](../src/app/HostEventQueue.h) | Deferred joins and departures, stable message order and per-peer byte accounting | The session supplies tick, connection and admission state. It disconnects peers over budget and applies a ready batch at a tick boundary. |
| [ReplicaStream](../src/app/ReplicaStream.h) | Terrain epochs, revisions, recovery, transaction assembly, LOD subscriptions, entity ordering and pending actions | The session owns sockets, applies accepted updates to the world and refreshes the inventory view. |
| [CheckpointPublisher](../src/app/CheckpointPublisher.h) | Autosave interval and incremental writer | The session validates the store, finishes pending simulation work and captures an immutable checkpoint. |
| [DimensionStepper](../src/app/DimensionStepper.h) | Round-robin cursor, simulation phases, fluid budgets and commit across participating dimensions | The session supplies player views, world rules and callbacks for lightning and block transactions. |
| [GameSession](../src/app/GameSessionUpdate.cpp) | Terrain preparation, player and plugin calls, presentation snapshot and host commit | A continuation skips input dispatch. Normal play and synchronous saves both reach `commitHostTick` after all active dimensions finish. |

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
the next commit. [Capture](../src/app/GameSessionPersistence.cpp) finishes an
older publication and any pending tick, then rechecks the store, plugin status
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

## Regression coverage

| Scenario | CTest names |
|---|---|
| Travel with unacknowledged actions, early and stale packets, reconnect and LOD | `lan_replica_stream_lifecycle`, `lan_game_replica`, `lan_lod_subscription_replacement` |
| Publication failure, retry, synchronous drain and reload | `session_tick_scheduling_and_input`, `game_session_flow`, `survival_progression_persistence_and_recovery` |
| Three occupied dimensions, zero-slice replay, travel and plugin order | `lan_multiplayer_simulation`, `gamerule_integration`, `nether_native_session_portals_and_anchors`, `plugin_game_session_integration` |

See [test execution](testing.md) and [module checks](modularization.md).
