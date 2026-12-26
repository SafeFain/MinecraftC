# Entity, generation, rendering and block shape extensions

The loader keeps the original ABI 1 tables and discovers optional versioned
interfaces through `MC_Host::query_extension`. Include
[`extensions.h`](../sdk/minecraftc/extensions.h), or use the size-checked C++
`Host::entities()`, `Host::worldgen()`, `Host::worldgenV2()`, `Host::render()` and
`Host::blockShapes()` helpers.
Unsupported names/versions return null. Set every descriptor's `size` and check
return codes. Registrations are copied, transactional and frozen before play.
Desktop libraries, [approved Android arm64 packages](../android/README.md#plugin-installation)
and compiled-in providers use the same extension contracts. On iOS, native code
must be compiled into the application. Portable data packages support entity definitions, flat
terrain generators and declarative render resources/passes.

## Entities

`minecraftc.entities` exposes type registration, lookup, spawn, snapshot, removal,
movement/state intents and spawn egg registration. New runtime types start at
4096; save and network code resolve namespaced keys. Builtin serialized types stay
0–13: item, cow, pig, sheep, chicken, zombie, skeleton, spider, blastling, arrow,
primed TNT, villager, zombie villager and iron golem. An explicit `target` such as
`minecraftc:entity_2` overrides a builtin mob; two overrides of the same type are
rejected. Items, arrows and TNT cannot be mob templates/override targets.

A definition supplies name, template type, health, collision size, speed, attack
damage, hostile/natural-spawn flags, drop item/count, optional package-relative
GLB/glTF and a state revision. Missing model paths borrow the template's builtin
model and animation graph. Custom models use the existing model loader and sibling
`.anim.json` contract. External glTF buffers must stay below the model directory;
package models load through explicit paths even while Title Storage is active. Host collision, gravity, terrain movement, light/spawn gates,
combat reach/sight/shields and rendering remain in effect. Natural types join the
existing passive/hostile pool and its population caps; a plugin can implement
additional spawn rules through queued `spawn` calls in gameplay callbacks.

A native callback observes spawn, decision, damage and death. Decision output
replaces template AI with horizontal velocity, a physical jump request, an optional
player attack target and optional JSON state. Decisions follow existing near/far
10/2 Hz scheduling. Player 0 is the host; `UINT64_MAX` means no attack. Host combat
rechecks visibility and reach. Damage/death callbacks are observations; spawn and
decision callbacks may replace instance state. Movement components must be finite
and within ±32. JSON state is at most 4096 UTF-8 bytes. State strings supplied in
output must be plugin-owned and remain valid until the next callback; do not return
a pointer into a local string. Snapshot buffers need space for the terminating NUL.

Runtime mutations queue at the existing actor-aware safe boundary. Clients cannot
mutate entities. LAN sends at most 512 nearest visible entities, further bounded by
its one MiB snapshot frame budget when instance JSON is large. Callback entity IDs are session-local and never serialized. Each
instance stores its JSON and `state_version` alongside its stable type key; a changed
state revision refuses load rather than interpreting old state silently. Set
`natural_spawn` false to use only explicit spawns. Custom spawn eggs are separate
`MC_SpawnEggDefinition` registrations, keeping the original ABI 1 item layout intact.

Data content can include:

```json
{
  "entities": [{
    "key": "my_plugin:grazer", "name": "Grazer", "template_type": 1,
    "health": 30, "size": [0.8, 1.2, 0.8], "speed": 1.5,
    "attack_damage": 2, "hostile": false, "natural_spawn": true,
    "state_version": 0, "drop_item": "minecraftc:wheat", "drop_count": 2
  }]
}
```

[`entity_demo`](../examples/plugins/entity_demo) registers a circling cow-like mob,
a real creative-catalog spawn egg and an explicit pig override.

## World generation

`minecraftc.worldgen` registers named generators and ordered modifiers for
registered dimensions. Overworld has handle 0; optional official Heaven uses 1.
Register additional dimensions before their generators; persist keys, not handles.
The create-world page selects each dimension's
generator, JSON parameters and modifiers. An empty generator key keeps the builtin
generator selected by the world type. These choices are saved with the world and
sent to joining clients; opening a world reuses its choices. Parameters must be a
JSON object of at most 4096 bytes. At most 64 distinct modifiers may be selected.
Changing selection/parameters requires creating a new world.

A native generator supplies pure column and voxel callbacks. Column output is the
surface authority for spawn, height and biome queries; voxel output supplies every
block at Y=-64..319. Height/water may be -65 to represent absence. Biome and block
IDs must be registered/valid. The callback receives seed, dimension and borrowed
immutable JSON parameters. Resolve block IDs during registration and retain them;
generation callbacks have no `MC_PluginContext` and may not call main-thread APIs.
They can execute concurrently, out of order or multiple times. Userdata must remain
immutable while workers run. Use coordinate hashes, never mutable random state.
Keep column output consistent with voxel output, including surface collision.

Modifiers emit at most 4096 absolute block positions for a host-owned 16×16 anchor
grid. Radius is 0–64 horizontally; output Y must be valid. The host calls all nearby
anchors, clips to the requested area and applies selected modifier order followed
by Z/X anchor order and callback output order. Later writes win, including AIR.
This ordering is identical for singleton, region, negative-coordinate and LOD
queries. Modifiers overlay builtin/custom terrain; delayed builtin structure writes
cannot replace decorated voxels. LOD applies exact modifier samples over its normal
approximate builtin terrain. Column height describes the generator before modifiers.

Generator/modifier keys, author revisions, parameter bytes and order contribute to
full cache identities; old base/LOD caches are rebuilt on a mismatch. Bump the
registration's revision whenever its deterministic output changes. Plugin output
has its own saved identity: see [generation requirements](saves-and-commands.md#compatibility-and-recovery).
Additional dimensions use the [dimension registration extension](plugins.md#dimension-registration-abi-1-extension-version-1). No automatic generation migration is supplied.

A portable flat generator is configured as:

```json
{
  "generators": [{
    "key": "my_plugin:flat", "name": "Flat Plateau", "revision": "1",
    "dimension": 0, "height": 48, "water_level": 47,
    "surface": "minecraftc:grass", "fill": "minecraftc:stone"
  }]
}
```

[`terrain_demo`](../examples/plugins/terrain_demo) implements seeded voxel/column
callbacks, `{ "base_height": 48 }` parameters and markers spanning chunk boundaries.
Data flat definitions use their registered heights/materials; parameters are passed
to native callbacks, and do not alter the data flat algorithm.

### Batch and multilayer LOD (worldgen extension version 2)

Query `MC_WORLDGEN_EXTENSION` with version 2 (`Host::worldgenV2()`) to obtain
`MC_WorldgenV2`. Version 1 tables/descriptors and `Host::worldgen()` remain available.
V2 registrations embed the original required column/voxel or decoration definition;
all added callbacks are optional. The frozen registry owns copied revision strings.
See [five-layer native example](../examples/plugins/worldgen_v2_demo/README.md).

`batch` receives an `MC_GenerationVolume` and host-owned `uint16_t` buffer. Fill
**every** slot using `x + z*width + y*width*depth`, where x/y/z are local offsets.
World coordinates are volume origin plus offsets. Current requests cover Y=-64..319
and at most 48 blocks per horizontal axis. Complete rectangular regions up to 3×3
chunks use one callback; missing/null/sparse chunks use individual chunk requests.
Results must equal `voxel` at every coordinate, before host modifiers/structures.
Missing batch callbacks retain point generation. The host validates and stages the
entire request (including modifiers and structure metadata) before publishing targets.

`terrain_lod` and `decoration_lod` receive a world-aligned `MC_LodCell` origin and
power-of-two cell size. Return at most `MC_MAX_LOD_SPANS` (384) inclusive world-Y
intervals through the host buffer/count. Terrain spans are sorted, disjoint, non-air
and contain valid block IDs. Decoration spans overwrite in returned order, including
AIR to clear terrain. Adjacent equal materials are merged during composition.
For one-block cells, terrain plus generator decoration must equal exact voxel output.
Larger cells may choose representative features: for example, retain a thin tree
or crystal within a fine cell and omit it in coarse cells. Keep this choice pure and
independent of tile boundaries, request order and scheduling. Empty output is valid.

Composition order is generator terrain, generator decoration, selected modifiers in
configured order, then existing host structures. Each V2 modifier's `decoration_lod`
replaces its own exact-decoration fallback, and must match `decorate` for size-one
cells. Missing callbacks retain existing center-point/voxel fallbacks. Builtin
terrain may also use V2 modifiers. Tiles and neighbor edges share the same sampling
function; exact loaded/edited columns retain their existing override behavior.
Fine cells up to two blocks retain custom crossed plants under the same mesh
policy as builtin Heaven plants; coarse cells omit noncolliding plant shapes.

All callbacks obey the existing concurrent worker contract: coordinates, seed and
immutable parameters only; no `MC_PluginContext`, main-thread APIs or GPU access.
Nonzero returns, exceptions, missing volume slots, invalid IDs, out-of-range or
invalid intervals/counts end generation through the existing fault channel. They
never trigger a silent retry through another generation algorithm. Native plugins
must respect the supplied buffer capacities; the SDK does not sandbox native writes.

A nonempty `lod_revision` (at most 128 bytes) is required when LOD callbacks are
registered. Change it when approximation policy changes; change the original
generator/modifier revision for exact output changes. LOD cache identity includes
these revisions, capability flags, generation selections and structure identity.
Derived exact column caches retain their exact generation/structure identity, so
LOD-only changes keep player edits available for far terrain and neighbor meshes.
LAN admission includes the new revisions/capabilities; save/LAN formats and builtin
Overworld/Heaven generation versions remain unchanged. Existing native package and
save compatibility checks still apply.

## Rendering

`minecraftc.render` registers owned shaders, RGBA textures, indexed triangle meshes,
uniform buffers, offscreen color targets, pipelines and ordered stage callbacks.
Handles are opaque and belong to the registering package. No Vulkan/SDL handles or
command buffers are exposed. The Vulkan adapter creates/releases resources on the
render thread and rebuilds pipeline/descriptor state after presentation changes.
A frame supplies stage, dimensions, time, floating world origin, view-projection,
resource revision and the number of host scene submissions available for redraw.

Stages are sky (0), shadows (1), terrain (2), entities (3), translucent (4) and
post (5). Passes run in descending priority and stable registration order. Each
stage permits one explicit `replace: true` pass; competing replacements reject
registration. Replacement suppresses that stage's builtin submissions while
callbacks can use `scene_draw(index, pipeline)` to redraw borrowed scene geometry.
Terrain retains near/far projection phases; entity geometry preserves current node
poses and skeletal deformation. Cloud, particle and UI systems remain separately
owned; the post stage runs before UI. Shadow draws require shadows to be enabled.

`draw` records a registered mesh/pipeline with column-major transform and RGBA tint.
World transforms use coordinates relative to `frame.origin`. With `clip_space=1`,
the transform acts directly in clip space. The host supplies Vulkan clip correction.
Target 0 means the active scene/presentation target; a registered target is offscreen.
Targets are cleared and rendered in dependency order before the main scene. Cycles
and foreign resource references are rejected. `MC_RENDER_SCENE_COLOR` samples the
resolved linear scene only in a post draw to target 0. The host still presents into
an sRGB swapchain and draws UI afterwards.

Shader SPIR-V uses one `main` vertex/fragment entry point. The interface is:

- Vertex input location 0: `vec3` position; location 1: `vec2` UV.
- Set 0 binding 0: `sampler2D`; binding 1: optional uniform block.
- Push constants: `mat4 mvp` then `vec4 tint` (80 bytes).
- Fragment output location 0: linear RGBA. Additional scene attachments are retained.

Uniform buffers are 1–16384 bytes and double-buffered; `update_buffer` must supply
exactly the registered byte count within a render callback. Textures are RGBA8 sRGB,
maximum 16 MiB payload; targets are RGBA8 UNORM with one sample and no depth attachment.
Disable depth testing for offscreen pipelines. Main scene pipelines use its supported
MSAA count; transparent pipelines blend and do not write depth. Depth-only shadow
variants use the vertex shader. There is no raw API or arbitrary shader interface.

Global registration limits are 256 resources, 128 MiB copied payload plus 64 MiB
color targets; shader binaries are at most 1 MiB and meshes at most 16 MiB vertex
payload/one million indices. Targets are at most 8192×8192 subject to the budget.
Data textures decode at most 2048×2048 and input files are at most 16 MiB. Each stage
accepts at most 512 draws per frame. Invalid callbacks/resource creation fail the
session through the existing restart-required fault path; native process crashes
remain outside that recovery mechanism.

Data arrays `render_resources` and `render_passes` use the same constraints. Resource
kinds are `shader` (`path`), `texture` (PNG `path`), `mesh` (`vertices` as XYZ/UV and
`indices`), `buffer` (float `values`), `target` (`width`, `height`) and `pipeline`
(`vertex_shader`, `fragment_shader`, optional `texture`, `depth_test`, `blend`).
References are already-declared namespaced keys; `minecraftc:scene_color` is the
scene alias. Passes specify `key`, numeric `stage`, `priority`, `replace`, optional
`scene_pipeline` and `draws`. Draws use mesh/pipeline/target/uniform keys, optional
16-float `transform`, four-float `tint` and `clip_space`.

[`render_demo`](../examples/plugins/render_demo) includes original GLSL and SPIR-V,
a color-grade post replacement, procedural texture, uniform updates and an offscreen
sampled overlay. Compile shader edits with `glslc effect.vert -o effect.vert.spv` and
`glslc effect.frag -o effect.frag.spv`. Each example builds independently with CMake
and links only the SDK headers.

## Block shapes and state families

Query `minecraftc.block_shapes` version 1 (`Host::blockShapes()` in C++).
The extension leaves the ABI 1 host and `MC_Block` layouts unchanged. Native
and data registrations freeze with other content; visual-only packages cannot
register shape gameplay. A failed registration rolls back the owning package.

`MC_BlockFamily` embeds an ordinary `MC_Block` and a template kind. Templates
allocate 2 slab, 8 straight stair, 64 door or 24 button block states. Each state
has a stable namespaced key: the default uses the family key, others append
`/state/N`. Treat these keys as generated content; do not register conflicting
keys or persist runtime IDs. Material, survival and drop properties are shared.
Plugin template and box-model items use their block geometry and face materials
when held or dropped; builtin item models retain their existing appearance.
Items reference the default state's key; placement chooses the facing/half and
attachment. Slabs require `full_block`, a namespaced full cube to merge into.
This may reference a block registered later in the same package.

Door parameters `manual_open` and `villager_open` are independent. Buttons use
`release_ticks` (1–65535 ticks at 20 Hz) and `arrow_trigger`; arrow occupancy
retains a pressed button, restarting its configured countdown when checked at
expiry. Repeated manual activation does not extend an existing pulse. Defaults
for JSON are both door permissions enabled, 30 ticks and arrow triggering
allowed. Native descriptors set flags/duration explicitly. Doors must be solid;
buttons must be non-solid; templates cannot override their geometry.

Data arrays `block_families` use ordinary block fields plus `kind` (`slab`,
`stair`, `door`, `button`) and the above parameters. They load after ordinary
`blocks`, before `items`. `block_geometry` entries identify an ordinary plugin
`block` and optionally provide `collision`, `selection` and `model` arrays.
Each box is `[minX,minY,minZ,maxX,maxY,maxZ]`; finite bounds must satisfy
`0 <= min < max <= 1`, with at most 16 boxes per group. A model array explicitly
selects box rendering and must be nonempty. Overlapping model boxes render their
union's exterior, using the block's face materials, alpha and render layer.

`MC_BlockGeometry` uses copied `MC_BlockBox` arrays. Omitted/null groups preserve
existing geometry; an explicit empty collision group disables collision, and an
empty selection group disables selection. A collision declaration determines
`solid` from whether it has boxes. Collision unions filling the complete voxel
normalize to a single cube so full-block support, spawning and power rules agree;
selection/model groups remain independent. Without an explicit selection group, selection
uses the resulting collision boxes. Without a model group, the existing cube or
cross rendering is retained; physical and visible shapes can intentionally differ.

`state`/`compose` query and construct state IDs for builtin and plugin templates.
Composition does not modify a world; use the semantic operations for runtime
door/button interactions and their paired states, timers and power.
`MC_BlockState.family` is the default-state handle; half encodes top slab/stair or
upper door. Unused fields must be zero. Button floor/ceiling directions normalize
to the existing two axes. `boxes` queries collision/selection/model geometry;
pass a null output to obtain the count. Model queries return a full box for cubes and standard box decompositions for
templates; legacy cross planes have no box model decomposition.

`set_door_open` and `press_button` take dimension and position and queue host
operations. Door opening respects `manual_open`; powering remains host-derived.
Operations preserve two-block door identity and normal button timers/power.
Clients cannot mutate; a guest callback cannot target another dimension. Accepted
queue operations may be rejected at execution if the block or session changed;
these rejections are logged, matching other queued host mutations.

See [native example](../examples/plugins/block_shapes_demo/README.md) and
[portable example](../examples/plugins/block_shapes_data/README.md).
No generic property engine, dynamic collision callbacks, curved stairs or
expanded redstone network is included. Builtin numeric IDs and generation output
are unchanged; existing save palettes and canonical LAN IDs carry every state.
Family policies and geometry participate in the gameplay handshake.

## Compatibility and regression checks

Save v27 stores keyed entities and dimension state. Other versions cannot open. LAN protocol v12 uses dimension keys for entity, player and terrain replication.
Peers must agree on the generation table and protocol version. Registrations and author behavior identifiers
participate in the existing exact gameplay handshake. Visual-only render packages
can differ across peers, while entity/generator registrations require gameplay scope.
The original ABI 1 table offsets and legacy native-entry support remain unchanged.

The [gameplay and presentation extensions](plugin-capabilities.md) add behavior, structures/loot,
actions/previews, time/environment, particles, held models and playlists.

CPU tests include `plugin_loader_content_events_and_persistence` and
`plugin_entity_worldgen_extensions` and `plugin_block_shapes_registration_and_runtime`. Desktop builds default to `MINECRAFTC_VULKAN_TESTS=ON`, including
`plugin_vulkan_extensions_readback`, GI and model/fog readback tests. GPU checks use a
real Vulkan device (software Vulkan is supported) and a display/Xvfb, skip with code
77 only when a display cannot be supplied, and reject installed validation-layer
errors. The render check compares pixels and exercises resize, suspend/resume and
resource destruction; CTest also checks API boundaries and mesh index-layer handoff.
