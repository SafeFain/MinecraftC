# Lighting, water and quality presets

All five presets share the same linear-light daylight model. Upward faces get
more sky fill than the underside of a block. Sunlight follows the current sun
direction and weather. A shadow removes most of the direct contribution while
retaining sky fill, block light and emissive pixels. Models pass their local sky
and block samples separately from material tint. World-space drops use the same
lighting functions. First-person hands and items share the player's sky and
block samples. Their normals use the independent hand projection and the world camera basis. They
sample shadow visibility at the eye and overwrite background surface tags
without writing into the opaque distance image. UI remains unlit.

| Preset | Maximum MSAA | Terrain cascades | Moving shadow map and range | Water | Voxel GI |
| --- | --- | --- | --- | --- | --- |
| Low | 1× | Off | Off | Transparent | Off |
| Medium | 2× | 1 | 256², 8 blocks | Angle-dependent sky | Off |
| High | 4× | 2 | 768², 24 blocks | Depth and 12 reflection steps | Off |
| Very High | 4× | 3 | 1024², 36 blocks | Depth and 18 steps | On |
| Ultra | 4× | 3 | 1536², 48 blocks | Depth and 24 steps | On |

The comparison menu uses the same budgets as the renderer. The table describes
requests. Hardware support determines effective sample count, target formats
and GI availability. Named presets adopt current defaults when loaded. Custom
retains the source quality budget and saved controls. Turning shadows off
also disables moving shadows. The reflection toggle controls the extra water
target. No changes are needed to worlds, network profiles or plugin manifests.

## Frame integration

- Terrain uses a cached directional atlas with absolute-world texel snapping.
  Animated opaque and cutout model instances reuse their current skinning
  palette in a separate, bounded orthographic projection. Their visibility is
  combined with terrain visibility using the darker of the two results.
- The cloud occupancy mask covers 64 × 64 cells around the camera. It is derived
  from the submitted cloud boxes when the cloud cache changes. Ground shading
  projects toward the light through that moving layer and fades at the mask edge.
- The 16/32/64/128-block cloud grid keeps its seeded horizontal coverage.
  The main base starts at Y=192, with occasional two-block downward steps
  and a one-block cap in dense cores. Only exposed bands and side runs are
  emitted. Each 32-byte instance carries four shared density samples.
  Bilinear thickness and its slope toward the active light control transmission.
  Recessed steps receive less direct light. Opaque clouds fade into sky color
  with distance and rain. A second bit plane distinguishes thin and thick
  cloud shadows. These changes reuse the existing passes and frame descriptor.
- Clear daylight weights the direct beam and reduces mid-distance extinction
  while preserving final extinction at the streaming boundary. Voxel GI uses
  incident light on exposed faces. See [GI validation](gi-performance.md)
  for its controls, comparisons and limitations.
- Sand, dirt, stone and grass tops use a stable cell hash to mirror isotropic
  texture samples inside a tile. Gradients and normal components follow the
  same transform. Tall grass shares its rooted geometry with the shadow mesh.
- Near fog range follows chunk distance. Far terrain extends the final
  extinction range for both models and blocks. The first portion stays clear.
- Scene color and the signed surface distance keep their existing meanings.
  Location 2 is reserved for GI albedo. Location 3 stores camera-to-opaque
  distance in R16F. MSAA resolves it alongside the scene. The LOD depth clear
  retires the far distances. Transparent draws leave the opaque distance intact.
  The water post pass derives optical path length from the difference of the two
  radial distances, checks distorted samples against the bed and shoreline,
  and projects reflection rays through the current camera. Off-screen rays
  fall back to the current sky gradient. This estimates the first visible
  water layer and cannot reconstruct hidden geometry or multiple interfaces.
  Negative-distance pixels carry the water interface's sky sample in the
  FP16 normal X channel, using two units per missing sky level and the
  remaining fraction for the octahedral normal. Surface alpha remains one
  for blending. Use unfiltered texel reads to decode this field. A dark
  bottom must not extinguish the reflected sky. Missing bed distances and
  partial resolves in front of the interface converge to deep-water scatter.
  Where the LOD clear leaves no opaque distance, resolved water alpha gives
  sample coverage. Divide the packed normal and distance by that coverage
  before decoding and composite only the covered fraction. Exit walls cannot
  replace the entry surface when seen from outside. Underwater views retain
  those walls.
- Without independent blending, suitable R16F targets or the reflection budget,
  water estimates transmission from the viewing angle and distance. Open
  water fades toward lit scatter at a grazing angle, while nearby shallows
  keep their transparency. This approximation needs no distance image. All enhanced toggles remain independent of material shading.

## Menu and HUD rendering

The startup island uses the presentation path while gameplay resources load.
In the main menu, animated teal cubes provide the background. Pause, sleep,
inventory and workstation panels can use the current world as their backdrop.
The UI marks the boundary before drawing foreground controls and text, so the
blur samples the background without blurring labels.

On frames with glass panels the Vulkan backend captures the backdrop,
filters it horizontally and vertically and composites it through the panel
edges. The blur targets use half resolution on desktop, quarter resolution
on mobile or Low. If the format cannot be filtered or allocation fails,
rounded controls remain usable. Chat and the in-game hotbar use translucent
panels without requesting a separate glass pass.

See [runtime architecture](runtime.md#locating-renderer-and-performance-work)
for renderer ownership. Compare gameplay frames with the same menu state
when using the [performance recorder](performance.md).

## Reproducible checks

Build the optional Vulkan benchmark in Release. Run each measurement three
times into independent folders, with the same machine, resolution, power mode
and window settings. Avoid competing build and GPU work. Compare the median of
the three per-scene medians and report P95 separately. Check for 600 distinct
GPU timestamp samples per run. VMA allocation bytes describe renderer allocations,
not total resident device memory.

```sh
cmake --build build-local --target vulkan_gi_benchmark
./build-local/vulkan_gi_benchmark assets build-local/outdoor-1 --width 1920 --height 1080 --scene outdoor --tier high --warmup 120 --frames 600
./build-local/vulkan_gi_benchmark assets build-local/review --width 960 --height 540 --scene review --tier high --warmup 12 --frames 24
```

Run `--scene deep --tier high` at 16:9 to check continuity across the
submerged steps and the open-water boundary. Unlike the original timing
fixtures, this case models vertical light loss using the water block's
actual damping. The readback compares two strips over both sand and stone.
Repeat with `--disable reflection` to check the fallback. At 16:9 with at
least 360 rows, `--scene estuary --tier high` checks the center of the
channel for a narrow dark seam at the near/LOD transition.
The large-scale comparison should also include a streamed save with the
player looking across the shoreline and a first-person item visible.

The outdoor fixtures cover a stepped shoreline, a grove with moving model
instances and an elevated ridge view. Review adds sunrise, sunset, night, rain,
storm lighting, snow-covered ground, overhead and submerged views, and the
Nether and Heaven lighting policies. The estuary repeats a canyon through
the far LOD pass to expose discontinuities along the waterline. The waterfall
adds intersecting glass, water, and a brick corner. The pasture runs the
in-game cow, sheep and pig assets through their animation graphs at a fixed
time step and rejects placeholder models. These are controlled synthetic environments.
Use the game for final biome, LOD streaming and precipitation checks. The
existing cave-entry fixture exercises torch and crystal light. A diagnostic
run may set `--disable` to `bloom`, `ao`, `shafts`, `reflection` or
`atmosphere`. Keep raw PPM images, frame CSVs and device metadata together.

For a resource lifetime check, use `--scene shore --tier high --cycle`. This
switches a single renderer through all five qualities and a reflection-disabled
configuration before warming up High again. Compare its PPM with an independent
High launch at the same resolution, warmup and frame count on the same GPU.

## Windows acceptance run, 2026-12-12

Release, Intel Iris Plus Graphics, 1920 × 1080, 4× MSAA and hardware sRGB.
The original renderer at `ee1ec8e` and the revised renderer ran the same
outdoor fixtures without the gameplay frame limiter. Each cell gives the
median across three runs, in milliseconds, before → after. Each run warmed
up for 120 frames and recorded 600 distinct GPU samples per scene.

| High fixture | GPU median | Change | GPU P95 | Screen effects | Composite |
| --- | ---: | ---: | ---: | ---: | ---: |
| Shore | 46.09 → 31.04 | −32.7% | 60.38 → 33.55 | 0.95 → 0.93 | 3.21 → 3.62 |
| Grove | 41.13 → 28.87 | −29.8% | 46.74 → 35.32 | 1.38 → 1.42 | 2.57 → 2.54 |
| Ridge | 30.44 → 25.03 | −17.8% | 40.85 → 27.08 | 0.94 → 0.91 | 2.99 → 3.22 |

All three medians stayed under the 10% growth limit with both new passes
enabled. VMA allocations grew from 505.0 to 566.9 MiB, including staging.
Instanced shadow rendering raised draw calls from 40 to 41 in these scenes.
After cycling presets, GI upload staging can retain its larger capacity.
The resulting High capture matched a fresh High launch byte for byte.

The new grove P95 varied from 29.94 to 37.11 ms. Among the slowest 30 frames
of its first run, median screen and composite times were 1.53 and 2.72 ms.
Existing timestamps cannot separate terrain, shadows and water inside scene
rendering. Some baseline frames overlapped build activity. Treat the comparison
as a local budget check on controlled fixtures. It does not predict performance
in arbitrary saves or on other devices.

## Water and daylight follow-up, 2026-12-12

Same Windows GPU, High, Release, 1080p and 4× MSAA. Each value below is
from the build before the final water-edge corrections. It is the median
across three runs after 120 warmup frames and 600 distinct GPU
samples per run. The comparison starts at `9e84af5`. The original three
outdoor fixtures also remain under the earlier 10% limit relative to
`ee1ec8e`. The two new views have no measurements from that older revision.

| View | GPU median (ms) | Change | GPU P95 (ms) | Draws |
| --- | ---: | ---: | ---: | ---: |
| Streamed shore | 69.86 → 70.10 | +0.35% | 85.09 → 79.26 | 829 |
| Deep steps | 26.64 → 26.16 | −1.79% | 29.54 → 27.69 | 50 |
| Shore | 31.10 → 32.14 | +3.35% | 33.24 → 34.99 | 41 |
| Grove | 28.34 → 29.34 | +3.52% | 30.38 → 31.89 | 41 |
| Ridge | 25.11 → 25.23 | +0.49% | 27.33 → 26.97 | 41 |

The streamed shore used an isolated save, Natural Pixels, 12 chunks of
near terrain, 128 chunks of LOD and a fixed camera, simulation and shader
clock. Streaming continued during capture. Median sampled peak VMA allocation
rose from 1579 to 1599 MiB, consistent with 98 versus 100 allocated 10 MiB
chunk pages. Synthetic views used 566.93 → 566.96 MiB at capture time.

The original deep steps showed a large discontinuity even with SSR, shadows or
AO individually disabled. At 960 × 540, median normalized green/blue intensity
differed by 0.46 across one bed edge. The interface light and depth fixes
reduced the difference to 0.03. The benchmark rejects differences over 0.19
and checks the shaded side separately so a uniformly black image cannot pass.

Targeted 960 × 540 readbacks after the edge corrections reduced the
estuary's largest single-row dip in normalized green/blue intensity from
0.217 to 0.013. With reflections off, the largest difference between the
two deep-water bands fell from 0.243 to 0.026. Both checks passed, along
with a visual check of the streamed shore during a turn, submerged view
and waterfall. The performance suite was not repeated for these fixes.
