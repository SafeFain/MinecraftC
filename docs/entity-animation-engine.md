# Flexible entity animation engine

MinecraftC drives its glTF mobs and players through versioned JSON action graphs
and a general layered animation mixer.

## Runtime behavior

- Action graphs declare semantic bindings, any number of ordered layers,
  override/additive blending, node masks, clip timing, fades, priorities,
  queues, and named timeline events.
- Per-entity mixers advance during game updates. Rendering evaluates the final
  local pose, composes joint matrices, and retains main-thread GPU ownership.
- Invalid mob graphs fall back to a built-in graph. Hostile attack events retain
  safe default timings even when their visual clip or graph is unavailable.
- Locomotion uses accepted autonomous X/Z displacement. Knockback does not
  start walking, blocked movement stops it, and the last valid facing direction
  is retained while idle.

## Assets and combat

The player rig shares the entity model runtime. Its pose controller reads
`PlayerVisualState` for local and LAN movement, gestures and sleep. Changing
perspective preserves the mixer timeline. A camera-space pose uses the two
view sockets to place the visible arms without changing the full-body animation.
The player looks along local −Z. Positive X pitch raises the head.
Standing and crawling aim clamp to ±70 degrees. Swimmers pitch the whole
body, and sleeping suppresses the head overlay. The rotation is applied
before composing the head sockets, so attached features follow the pose.
Player registration is independent of serialized entity IDs and per-dimension mob lifetimes.

Appearance revision 7 retains motion revision 6 for all 23 native mob rigs.
Four projectiles retain their earlier generation path. Graph schema 1 still supports older plugin
assets. New native loops vary in speed and phase by behavior seed. Timed actions
keep their original simulation clocks. Movement selects ground, rising, falling,
landing or flight poses. Sleep and death suppress gaze. The pose controller
updates once per simulation step, then rendering applies the local head rotation
before composing joint globals. Attached ears, snouts and tusks inherit it.

## Multiplayer

LAN v12 requires matching peers. Entity batch schema 3 carries look angles
in units of 0.0001 radians, grounded and gaze flags, and an action sequence
with elapsed milliseconds. A new sequence starts the current action at its
reported time without replaying earlier events. Older ticks are ignored. Ordered
updates can share a tick in the same epoch and dimension. Live scale uses age and cube level.
Death snapshots freeze scale, profession, level, juvenile and saddle flags for
late arrivals. A separate integer hash of the saved and replicated behavior seed
selects one of three looks. Changing profession, becoming infected and recovering
keep the same seed. Juvenile villager rigs shorten limbs and raise the head-to-body
ratio before global composition. The original half-height root scale remains.
Only the current LAN protocol and entity schema are accepted.
Pose interpolation is transient. [World and profile formats](saves-and-commands.md#compatibility-and-recovery)
store the underlying game state independently of the animation graph.

## Validation

The model contract regenerates GLBs and graph bindings, including the separate
transparent slime shell. Registry and mixer tests exercise movement transitions,
turn limits, playback seeking and fallback. LAN integration covers snapshot
bounds and schema rejection. See [model benchmarks](gltf-entity-model-engine.md#performance-validation).
