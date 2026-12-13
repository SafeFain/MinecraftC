# Flexible entity animation engine

MinecraftC drives its glTF mobs through versioned JSON action graphs
and a general layered animation mixer.

## Runtime behavior

- Action graphs declare semantic bindings, any number of ordered layers,
  override/additive blending, node masks, clip timing, fades, priorities,
  queues, and named timeline events.
- Per-entity mixers advance during game updates. Rendering evaluates the final
  local pose, composes joint matrices, and retains main-thread GPU ownership.
- Invalid graphs fall back to a built-in graph. Hostile attack events retain
  safe default timings even when their visual clip or graph is unavailable.
- Locomotion uses accepted autonomous X/Z displacement. Knockback does not
  start walking, blocked movement stops it, and the last valid facing direction
  is retained while idle.

## Assets and combat

Revision 6 generates 23 native mob rigs. The player and four projectiles
retain their earlier generation path. Graph schema 1 still supports older plugin
assets. New native loops vary in speed and phase by behavior seed. Timed actions
keep their original simulation clocks. Movement selects ground, rising, falling,
landing or flight poses. Sleep and death suppress gaze. The pose controller
updates once per simulation step, then rendering applies the local head rotation
before composing joint globals. Attached ears, snouts and tusks inherit it.

## Multiplayer

LAN v11 requires matching peers. Entity batch schema 2 carries look angles
in units of 0.0001 radians, grounded and gaze flags, and an action sequence
with elapsed milliseconds. A new sequence starts the current action at its
reported time without replaying earlier events. Older ticks are ignored. Ordered
updates can share a tick in the same epoch and dimension. Live scale uses age and cube level.
Death snapshots retain scale independently, including for late arrivals.
All pose interpolation is transient. Save v25 and profile v7 are unchanged.

## Validation

The model contract regenerates GLBs and graph bindings, including the separate
transparent slime shell. Registry and mixer tests exercise movement transitions,
turn limits, playback seeking and fallback. LAN integration covers snapshot
bounds and schema rejection. See [model benchmarks](gltf-entity-model-engine.md#performance-validation).
