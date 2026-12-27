# GameSession refactoring plan

[GameSession](../src/app/GameSession.h) coordinates world lifetime, local play,
host authority and LAN replicas. Its implementation spans multiple files, all
with access to the same private state. The first two stages isolated tick
scheduling, local input and the host event queue for testing without a world.

## Implemented boundaries

Production and test sessions share two libraries. `minecraftc_session_ticks`
depends on core input and GLM. `minecraftc_session_lan` uses the event types
and byte limit from `minecraftc_network`.
[CMake](../cmake/MinecraftCBoundaries.cmake) limits direct includes of each
header to its implementation, the session header and the focused tests.

| Owner | Responsibilities | Boundary with the session |
|---|---|---|
| [HostTickScheduler](../src/app/HostTickScheduler.h) | Elapsed time, per-frame start limit, pause and step, suspended state, commit history and timing CSV | The session supplies elapsed time and work durations. Terrain readiness controls when a start is consumed. Only a completed tick pays down debt. |
| [LocalTickInput](../src/app/LocalTickInput.h) | Orientation preview, ordered actions and accumulated movement | The session routes replica input separately, dispatches the detached action batch and consumes movement edges once per new tick. |
| [HostEventQueue](../src/app/HostEventQueue.h) | Deferred joins and departures, stable message order and per-peer byte accounting | The session supplies tick, connection and admission state. It disconnects peers over budget and applies a ready batch at a tick boundary. |
| [GameSession](../src/app/GameSessionUpdate.cpp) | Terrain preparation, player and plugin calls, presentation snapshot, dimension cursor and publication | A continuation skips input dispatch. Normal play and synchronous saves both reach `commitHostTick` after all active dimensions finish. |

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

## Proposed order

Keep application callers on the existing session API while moving each state
transition to one owner. Pass the specific data needed by that owner. Giving a
new component a mutable session reference would preserve the original coupling.

| Stage | Change and dependency | Evidence before moving on |
|---|---|---|
| 3. Replica lifecycle | Move epoch-scoped chunk revisions, recovery requests and pending actions from [the client](../src/app/GameSessionClient.cpp) into a replica owner. Reuse existing LOD subscriptions and separate transport from world mutation. | Exercise reconnect, stale packets and travel with outstanding work. Run `lan_game_replica` and `lan_lod_subscription_replacement`. |
| 4. Checkpoint publication | Separate autosave timing and pending publication from [snapshot capture](../src/app/GameSessionPersistence.cpp). Keep capture at a completed tick with valid stores and no pending entity transfer. | Inject publication failure and verify synchronous drain, leave and reload. Run `game_session_flow` and `survival_progression_persistence_and_recovery`. |
| 5. Dimension advancement | Move the round-robin cursor and per-dimension work budgets behind an interface that takes occupied dimensions and player views. With publication boundaries explicit, the session can commit once all phases complete. | Compare normal and zero-slice replay, travel and plugin call order. Run `gamerule_integration`, `nether_native_session_portals_and_anchors` and `plugin_game_session_integration`. |

Keep player destruction ahead of world teardown, drain worker access before
releasing stores and preserve the [tick order](runtime.md#host-tick-and-continuation).
These extractions should leave save formats, wire protocols, generation and
plugin ABI unchanged. Run the [module checks](modularization.md) and full
desktop suite after each integrated stage.
