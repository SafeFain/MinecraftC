# Block updates

The authoritative world runs at 20 game ticks per second. Each dimension has one
ordered event set. A position index supports replacement and cancellation. Redstone
uses component identities, and removing a block cancels its ordinary timers.
Fluid events keep the earliest deadline for each liquid unless explicitly rescheduled.

Each tick processes ordinary events before circuit propagation. Circuit work can
continue across frames without advancing the clock. Fluids run after piston commits
and can defer work past their frame deadline. Random sampling follows fluids.
Direct neighbors are visited in FaceDir order. Chained support checks use a worklist.
A simulation call can process 4,096 notifications. A game tick can process 1,024
ordinary events, start 128 falling blocks and visit 2,048 leaf search nodes.
The fluid limits remain 256 updates per tick and 512 per frame.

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
Sampling reserves a quarter of the 16,384 random draws for canopy checks and can
use any leftover crop draws. Selected leaves schedule a local breadth-first search
for the next game tick. The search reads the current canopy, so reconnecting a
trunk before execution protects the leaves. No distance cache is saved.
Setting randomTickSpeed to zero stops leaf decay. BlockDrops controls natural drops.

Storage v26 records protected leaves, pending gravity, support, leaf and fluid checks, circuit
state, remaining button and resource timers, and airborne blocks. Flow depths are
reconstructed from terrain and sources. Old worlds are listed by directory name
and cannot be opened or converted. Generation stays at v23.
