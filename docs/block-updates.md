# Block updates

The authoritative world runs at 20 game ticks per second. Each dimension has one
ordered event set. A position index supports replacement and cancellation. Redstone
uses component identities, and removing a block cancels its ordinary timers.
Fluid events keep the earliest deadline for each liquid unless explicitly rescheduled.

[BlockMutationService](../src/world/BlockMutationService.h) validates a batch
before writing and records changes in commit order. [BlockUpdateSystem](../src/world/BlockUpdateSystem.h)
drains neighbor changes and owns the resumable ordinary update cursor and leaf
cache. [BlockTimeline](../src/world/BlockTimeline.h) tracks missing neighbors
and parks timers outside the simulation window. Resuming preserves identity,
sequence and remaining delay against the appropriate ordinary or fluid clock.

Each tick processes ordinary events before circuit propagation. Circuit work can
continue across frames without advancing the clock. Fluids run after piston commits
in logical batches of up to 256 cells per dimension. The host deducts actual work from a 512-cell frame allowance. Random sampling follows fluids.
Explosions check the loaded partner of a bed, door or sunflower before
removing the structure and evaluate its loot once.
Direct neighbors are visited in FaceDir order. Chained support checks use a worklist.
A simulation call can process 4,096 notifications. A game tick can process 1,024
ordinary events and start 128 falling blocks. A slice can expand 2,048 leaf
nodes. A suspended search retries the current leaf with a fresh node allowance
and retains the ordinary event and gravity counters.


## Attachments

Standing torches use the existing ID 40. Wall torches and oriented crystal clusters
append 14 states after the redstone range. The face points from the support into
the attachment. Player placement and neighbor updates validate the same face.
Torches have selection bounds but no movement collision. Losing the original
support removes the attachment once, even if another wall is nearby. Unloaded
supports defer validation until the neighbor is available.

After loading overrides and structure writes, a legacy torch without a usable
floor is checked for a wall in north, south, east, west facing order. This runs
as an ordinary support update and leaves the v23 generation cache unchanged.

## Scheduled updates

For blocks with an outstanding transition, redstone keeps the first transition.
Ordinary events at the same deadline use kind and coordinates as tie breakers.
Equal-deadline fluid updates follow registration order. An unloaded chunk retains
the remaining delay. Loading it binds events to the restored state without
generating placement pulses.

Sand, red sand, black sand, gravel and anvils check missing support after two game
ticks. Only anvils cause impact damage and wear. Removing soil can uproot crops,
flowers and stacked plants. Natural leaves can decay on a random tick if no trunk
is reachable in six face steps through leaves. An unloaded boundary defers the
decision. Player-placed leaves persist, including after a piston moves them.
A random-tick section contains 4096 cells. Generated and edited cells share the
same index. Each active section containing a modeled behavior receives up to
4096 independent draws per tick. The default is three. A 16384-draw slice
retains the section and draw cursors. Zero stops random ticks including lava
ignition, while scheduled flow continues. A selected leaf schedules a check
for the next tick. Nearby searches share a graph within a slice.
Confirmed paths to wood survive across ticks. Trunk and leaf edits invalidate
the surrounding sections within six steps. Unknown paths wait on the missing
chunk and are checked again when it becomes active. Reconnecting a
trunk before the check protects the leaf. BlockDrops controls natural drops.

## Host tick scheduling

The host accumulates integer nanoseconds and starts at most four new 50 ms
ticks per frame. A 4 ms soft time budget permits yielding after entity updates,
weather, block entities, ordinary updates, each circuit phase, piston reactions,
fluids and random ticks. A host fluid slice always examines at least one due
event when it has logical allowance. Door power work runs once before piston
processing, including when pistons require several frames. The scene retains
the prior player, weather, fishing and entity views during these continuations.
Mouse look can still preview queued input. The local presenter interpolates
actors, drops and orbs from their pre-tick positions using the clock remainder.
An absent identity, changed type or displacement over four blocks snaps to the
new pose. Positions used for collision, persistence and LAN stay authoritative.
The dimension clock advances after all occupied dimensions finish. A synchronous
save drains any running simulation phases without starting a new tick.
Plugin update events use a fixed 50 ms interval. Pre runs after the streaming
barrier. Post runs once on completion unless a fault or portal interrupts
the update. A continuation never repeats pre. The host requests an eight-chunk
simulation radius around players in streamed worlds, independently of view
distance. The streamer uses the union for generation and separate sets for
rendering and simulation.

## Simulation diagnostics

For frame time, GPU work and worker queues, use the [performance recorder](performance.md).
For an individual timer or delayed neighbor update, start here.

Press F3 in local gameplay to toggle the host timing overlay and a 9 by 9 map
of queued non-circuit timers around the player. The overlay reports rolling
timing samples, backlog, continuations and cumulative event counts. TPS shows
the effective rate over up to 100 commit intervals, capped at the logical
20 TPS during catch-up. The CSV retains raw intervals. MSPT and nearest-rank
percentiles use up to 600 samples. Reduced
Debug Info hides the overlay. In single-player with the overlay open,
F6 pauses or resumes ticks and F7 requests one tick while paused. Paused
time adds no clock debt. F8 toggles tracing and starts a fresh history when
enabled. Use Ctrl+F8 for the highlighted block or Shift+F8 for its chunk.
Without a highlight, the filter uses the cell at the player's feet. F9 writes
up to 8192 events from the current dimension to simulation-events.csv and up
to 600 committed tick timings to simulation-timing.csv in the data directory.
The same export writes simulation-pressure.csv. Each row groups live queued
events by dimension, chunk and event kind. It reports queue size, boundary
waits, overdue count and longest delay in ticks. The in_progress flag marks
a sample taken during a partial host tick. Parked chunks are outside the
live queue. The export groups events on demand and keeps no pressure history.
The [II] and [*] indicators denote pause and trace respectively. Registration sequence and instance identity distinguish executions
at the same coordinate.

## Checkpoints and recovery

Storage v27 includes dynamic flow overrides, pending fluid registration order,
protected leaves, gravity, support and leaf checks, circuit state, button and
resource delays, and airborne blocks. Six metadata subversions describe voxels,
block state, events, circuits, entities and simulation data. Earlier worlds
remain listed as incompatible. Generation stays at v23.

Entity records carry pickup and action cooldowns, stuck and burn timers,
hurt immunity, portal delays, the native tick remainder, provocation and sleep
flags. Attack duration, event type, impact time, elapsed time and the impact
latch travel together. Chunk eviction, checkpoint encoding and entity transfer
use the same record layout. Runtime IDs and navigation caches remain transient.
An entity checkpoint includes occupied and dirty partitions. A move marks
both endpoints so the previous partition is written even when it becomes
empty. An untouched empty partition requires no write.

Each dimension saves the last scheduler sequence before any chunk reloads.
Button release and resource restoration preserve their original event sequence
and block generation. Spawn attempts, player rotation for spawning, spawner
and village timers, village action cursor, experience randomness, orb merging
and the host pickup delay also resume per dimension. Guest pickup delays
belong to the current connection.

LAN plugin commands are admitted and rate limited on receipt. The host
dispatches accepted commands at input freeze in peer and action order,
after checking the current dimension epoch and player state. Local console
commands finish any partial tick before reading the world. Plugin operations
from a running tick are flushed at its commit boundary.

Local host metadata also records velocity and view angles, selected slot,
ground and flight flags, air and damage timers, equipment randomness,
portal dwell and cooldown, and the fishing simulation. An active rod must
still match its saved slot and wear. Plugin recovery that moves the host to
a safe spawn skips the old movement and fishing state.

The host finishes a running tick before encoding a save. The host freezes
the content palette once. Each partition owns a detached byte buffer for
assembling the payload, header and checksum. Only the owner writes files,
in path order, after every encoder has completed. The checkpoint writer
stages immutable partition payloads as `.tick-stage` siblings. Once all files
are ready it publishes a checksummed `.tick-commit` manifest containing paths
and payload checksums. Recovery verifies the whole set, including files already
renamed, before completing outstanding renames. A missing or damaged partition
stops recovery. Files staged before the manifest was published are ignored.
Piston motion journals and entity transfer records retain their own recovery
paths.

## Reproducing simulation workloads

The session test accepts an optional output directory with
`session_flow_tests --gamerule-tests <assets> <output-directory>`.
Each host CSV contains 20 commits, the movement and rule changes from the
fixture and five subsystem digests. The filename uses the frame rate or 0
for irregular intervals. The test compares each commit with the first run.
It reports the first mismatching tick and subsystem.

Build the simulation_benchmark target and run it without arguments for a
300000-event scheduler replay. Its --check mode runs the shorter CTest case.
The replay compares per-tick event digests across five propagation budgets.
The default run also times idle scheduler ticks, disconnected and connected
wire graphs, and chunk event pause/resume. Use --bulk for the separate
million-block test. It warms up once and reports the median of five full
runs including verification of every destination.

Use `simulation_benchmark --natural` to exercise 2,500 four-block sand
columns and a 100 by 100 canopy with ten layers of leaves. The sand test
removes the base, runs the entity manager, checks every landing cell and
rejects residual entities. The canopy test selects every leaf once, then
checks that only the six layers nearest the logs survive. This isolates
connectivity from random sample coverage. Both scenarios include world
setup and verification in the elapsed time. CTest runs smaller instances.

Use `--fluid` for a 100 by 100 by 10 basin. The test fills the top layer
with sources, checks the 256-cell logical limit on every tick and verifies
that the queue drains with water in every cell. The small CTest run compares
the same scenario with and without an expired deadline before each tick.
Use `--slices` for a separate warmup and five measured scheduler replays
per slice size. Timing comparisons require a machine with comparable load.

For functional checks on a busy machine use `simulation_benchmark --verify-large`.
It runs the large gravity, leaf and bulk tests once and compares the pool
digest with and without interruptions. The bulk case requires skipping at least
80% of the seven support candidates per changed cell and verifies all cells.

## Batch writes

The target determines which batch modes are valid. Coordinates passed to
`World::beginBlockEditBatch` are absolute. Chunks accept local X/Z and
absolute Y through `Chunk::installBlockBatch`.

| Mode | Target | Commit behavior |
| --- | --- | --- |
| Normal | World | One placement, including removal of a previous structure partner |
| Atomic | World | Validate the entire structure and publish its final states together |
| Bulk | World | One bounded slice of independent groups |
| Explosion | World | Remove blocks and their partners, rejecting non-air writes |
| Generation | Chunk | Install ordered structure or decoration writes and maintain the terrain base |
| Restore | Chunk | Apply durable overrides or replica edits without modifying the terrain base |

Live transactions validate reservations before publication. Pistons reserve
their cells and write their journal before entering the same atomic commit.
Each transaction writes all voxels before relighting, neighbor callbacks
and LAN publication. Repeated writes to a cell in a live batch select the
last value. Separate timed edges must remain separate transactions.

Chunk installation validates the entire input before taking the write lock.
It does not emit placement callbacks or observer pulses. Generation still
builds private terrain arrays in generator order. Cross-region changes to
resident chunks pass through the completion consumer. It applies decorations
before structure overwrites and preserves local edits.

BulkBlockEdit accepts a repeatable source of independent groups. A group may
contain up to 8192 writes. A slice commits through World::BlockEditBatch and
advances its cursor only after validation succeeds. A blocked slice can be
retried after the required chunk or reserved position becomes available.
A caller needing atomicity across several cells supplies them in one group.
The optional worker-pool overload prepares large slices in ordered ranges.
The main thread reads the source. Workers only receive owned writes and
coalesce repeated positions. Subsequent calls return Pending while the jobs
run. Main-thread validation sees the current chunk and piston reservations.
On a blocked slice, the next call rereads its source at the original cursor.

## Read-only work

The host partitions independent inputs by ordinal when the worker pool is
idle. It computes one range itself and joins every submitted range, including
on exceptions. An occupied pool or a single worker uses the serial path.
Result slots follow input order. Simulation mutations, event registration
and publication stay on the main thread.

Section counts are computed under a chunk read lock and checked against
the block revision before installation. Dense leaf checks can share a
section snapshot and a six-step multi-source search. Only witnessed paths
are reusable. Inconclusive results use the regular cross-section search.
Dust geometry jobs receive candidate connections and block IDs for the
current scan slice. The owner merges edges in scan order, then resolves
unknown boundaries and signal propagation. Component sampling, observer
pulses and burnout timers retain the existing tick stages.

The vulkan_lan_smoke executable accepts --debug followed by the asset
directory and an isolated output directory. It compares the panel area
with and without the overlay and writes simulation.ppm for inspection.

Use `simulation_benchmark --circuits` to build 1,000 independent lever and
dust circuits in a World. It toggles one lever, checks every output and
compares graph visits with initial construction. This counter measures the
dust graph traversal only. Lifecycle and device sampling are separate work.
A second case clocks two observers across the X=0 seam for 10,000 ticks,
checking high duration and comparing the output digest with one unit of
work per slice.

The dust solver starts each affected component at zero. Its frontier only
raises a cell's strength and every edge attenuates by one. A fixed component
therefore allows at most 15 successful increases per cell in one propagation
pass. Scheduled devices use positive delays for follow-up transitions.
