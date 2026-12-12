# Lighting, water and quality presets

All five presets share the same linear-light daylight model. Upward faces get
more sky fill than the underside of a block. Sunlight follows the current sun
direction and weather. A shadow removes most of the direct contribution while
retaining sky fill, block light and emissive pixels. Models pass their local sky
and block samples separately from material tint. World-space drops use the same
lighting functions. UI and first-person items keep their own presentation.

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
- Without independent blending, suitable R16F targets or the reflection budget,
  water uses a simple angle-dependent tint. The base path requires no new
  distance image. All enhanced toggles remain independent of material shading.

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
