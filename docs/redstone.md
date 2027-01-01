# Redstone circuits

[RedstoneSystem](../src/world/RedstoneSystem.h) owns circuit evaluation,
graph state and the cursor for budgeted work. [PistonSystem](../src/world/PistonSystem.h)
owns moving blocks, reservations, collision sweeps and journals. The runtime
publishes grouped changes through a transaction subscription. A replica
validates the batch clock, columns, block IDs and motion reservations before
installing the batch. It cannot mutate the authoritative motion vector.

Redstone runs on the authoritative World at 20 game ticks per second. A redstone
tick is two game ticks. Each dimension shares one [scheduled event queue](block-updates.md) among its block behaviors and never powers another
dimension. Replicas send interactions and receive committed terrain/motion state.

## Building circuits

Place redstone dust on a supported top face. It branches horizontally and follows
unobstructed one-block steps; strength falls by one per dust connection. Interact
with dust to toggle its automatic cross/point setting. Water and support removal
break attached components and produce the normal material drop.

Levers and redstone blocks supply continuous power. Existing wood/stone buttons,
arrow-triggered wood buttons, wood/iron doors and TNT use the same directional
signal queries. Multiple inputs use their maximum strength.

- Torches invert their support's power after 2 game ticks. Eight off transitions
  within 60 active ticks burn a torch out for 160 active ticks.
- Repeaters face from input to output, restore strength 15 and cycle through 1–4
  redstone ticks on interaction. Side repeaters/comparators lock them. A short
  on pulse receives the configured minimum output duration.
- Comparators face from rear to front. Interaction toggles comparison/subtraction;
  rear and side signals are sampled with a 2-game-tick delay. Chests, furnaces and
  brewing stands report normalized inventory fullness, including through one
  conductive block; strength 15 on that block takes precedence. Inventory changes
  invalidate comparator readings without firing observers.
- Observers watch their front and pulse out their back after a delay of 2 ticks.
  The pulse lasts 2 ticks at strength 15. Repeated notifications coalesce; chunk loading does not
  count as a block change.
- Lamps turn on immediately when their circuit commits, and turn off after 4 ticks
  without power. TNT is handed to the existing authoritative ignition queue once.

## Pistons

Ordinary and sticky pistons work in all six directions. They validate the entire
chain before moving up to 12 blocks. The push fails if it would move more blocks,
reach an unavailable chunk, cross a world boundary or hit an immovable block. Containers, spawners, bedrock,
obsidian, portals and protected workstations block movement. Fragile attachments
break once; ordinary movable block states retain their orientation/state.

Movement takes two game ticks. Ordinary pistons retract without pulling; sticky
pistons pull one movable block. Collision and entity/item displacement use the
simulation's swept shapes. Rendering interpolates those results. Motion reserves
all source/destination cells and pins their chunks until it completes. The short
reservation prevents mining a second reward from an in-flight block/base.
Spectators are excluded from sweeps; static obstacles stop displacement. Source,
destination and border meshes are refreshed together before the next draw.

An atomic per-piston journal owns blocks in flight and their progress. It is
written before voxel changes; every affected chunk load overlays the same record.
Completed records are removed only after all affected chunk files are saved.  Saves finish an incomplete logical
circuit tick before flushing its block states/timers. A loaded motion resumes
only when its required chunks are available; loading never generates a neighbor
solely to run a circuit.
Explicit plugin recovery settles surviving in-flight content in its staged copy
and retires the journals, leaving the original world available for recovery.

LAN transfers the complete cross-chunk result and motion snapshot as one logical
transaction. Large payloads use bounded fragments and publish only after complete
validation/assembly. Duplicate fragments have no additional world side effects;
stale epochs are ignored and malformed/out-of-order fragments are rejected.

## Survival and compatibility

Generation v23 adds normal/deepslate redstone ore with independent seeded veins,
iron-pickaxe harvesting, XP, Fortune and Silk Touch. Lit ore emits light, not a
redstone signal. Underground slime chunks provide the three slime sizes and
slimeballs; Peaceful suppresses spawning/splitting. Sticky pistons and all circuit
components have survival recipes; redstone blocks can be packed/unpacked.

World storage v27 and LAN protocol v12 carry circuit state. See
[compatibility and recovery](saves-and-commands.md#compatibility-and-recovery)
for generation and player profile requirements.

The behavior target is common Java 1.21.11 circuits. Quasi-connectivity, zero-tick
or duplication exploits, update-order tricks, sticky short-pulse block spitting,
slime-block structures and swamp/moon slime spawning are outside this feature.

## Same-tick feedback

While processing due events, each device has frozen inputs and can schedule
transitions for its own instance. The host keeps output private while further
events for that instance are due. Brent's cycle detection retains one comparison
point across slices. A hash match requires equality of the device state, inputs,
burnout history, pending observer pulse and local event list.

A repeated state restores the device and its original timers. Due work retries
on the next tick and future deadlines stay unchanged. The host logs the tick
and position. Other devices continue. A slice ending never counts as a cycle.
Normal clocks schedule follow-up transitions on later ticks.

## Component checks

Each dimension keeps an ordered set of positions to sample. Placement,
removal and signal changes wake nearby devices and consumers, including
receivers behind one conductor. Changing the shape of powered dust wakes
its receivers even if its strength stays constant. Inventory edits wake
comparators facing away from the container at a distance of one or two.
Activation changes recheck the edges of adjoining chunks.

Each sampling pass visits a position at most once, resuming in coordinate
order after a budget interruption. Dust propagation and due events can add
positions before the output pass. Lamps and pistons use the resulting set.
Doors and TNT have a separate ordered queue. Observer notifications still
record individual visible changes. The scheduler owns identity and deadlines.

Devices with active timers or torch history stay queued to advance their
saved remaining times. Blocked pushes retry because a distant obstruction
can disappear without a change to power. Releasing a piston reservation
also wakes the affected position.

## Validation

`simulation_benchmark --circuits` compares a one-entry work budget against
full device sampling. It compares block and saved timer state after each
tick and counts samples for 1,000 lamps and 1,000 TNT blocks at rest and
after a single control changes.

World traces cover default and tiny work budgets, source removal, component
identity, signal timing, comparisons, burnout, motion, boundaries, support drops
and save/reload. Separate tests cover generation/material/entity rules, atomic
wire codecs, two real LAN clients with reconnect, and Vulkan pixel readbacks for
wire strength, repeater settings, moving blocks and the slime model. Full execution
results and warnings belong in the active task record and its final archive.
