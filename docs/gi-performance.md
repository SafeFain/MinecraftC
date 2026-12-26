# GI quality and performance validation

Use [Settings → Performance](performance.md) and the Vista scenario to
investigate frame delays in a playing world. The standalone benchmark
below isolates fixed scenes and lets you compare GI settings at a fixed
exposure. Keep captures from those two workloads separate.

Very High and Ultra use colored voxel bounce with independent reflected/emissive
scales (2.4 and 2.0). Exposure and the serialized strength slider retain their
existing meaning. Valid stationary receivers refresh alternate 8×8 pixel tiles on each
reuse of their own swapchain image. Moving/disoccluded receivers trace immediately;
zero temporal stability disables reuse. Conservative hierarchy skips require
converged source data. Traversal reads maximum opacity from irradiance alpha
to identify empty cells. Only occupied coarse cells need a separate mask
lookup to resolve the current subcell. Only finer window boundaries can cut the
interior of a world-aligned skip. Each of the four footprint taps checks
visibility separately before evaluating directional radiance.

Source copies are capped at four chunks/frame. Coarse occupancy/exposure work is
resumable and capped at 98,304 source-cell visits/frame; incomplete or cancelled
revisions are never published. Source order remains near-to-far. Small environmental
changes refresh one level/frame; large changes invalidate history and relight all
levels immediately. Unrelated settings retain the cache.

## Surface lighting and validation (2026-12-12)

Opaque block interiors normally have no sky light. The cache reads incident
sky and local light on the outside of each exposed face, including across
loaded chunk borders. Missing neighbors remain closed. Only reflecting
surfaces contribute to the coarse color average, while buried cells still
participate in conservative occupancy.

The 24-byte auxiliary record stores four sky nibbles above exposureHi bit 15
and two above coverage bit 23. Bits 24–29 of emission mark local light by
face. Emission RGB remains in bits 0–23 and is sampled separately at the
geometry hit. The injector uses hemispherical sky fill and directional light
on exposed faces, with a soft cutoff for indirect sky under roofs. The trace
weights the three facing sides using their light and projected coverage.
A voxel still has one RGB radiance estimate. This approximates visibility
and color mixing on coarse cells, especially at corners. It does not trace
a separate solar shadow ray for each voxel.

Indirect illumination is added after screen AO. Bright surfaces already
receive an analytic sky/ground fill, so the composite limits overlap there.
In dim areas part of the PBR Neutral black offset is evaluated on the base
layer to retain low-energy neutral bounce. Zero indirect light preserves
the original response. The two signed octahedral normal encoders now map
axis-aligned negative Z into a corner instead of positive Z.

Use the same tier with and without GI. The optional diagnostic mode skips
timing samples, settles the source queues and aligns the grove model pose.
It saves the display PPM, device state, linear effects (half-resolution
RGBA float32 with AO in alpha on these tiers) and a lighting CSV. Keep
the original synthetic light fields available by omitting --world-light.

```sh
./build-local/vulkan_gi_benchmark assets review-on --scene grove --tier very-high --world-light --capture-only --width 768 --height 432
./build-local/vulkan_gi_benchmark assets review-off --scene grove --tier very-high-off --world-light --capture-only --width 768 --height 432
```

Repeat with ultra and ultra-off. Use clouds at High for an upward view.
The shadow override joins the existing outdoor --disable options.

Windows Release, Intel Iris Plus, 768×432 fixed grove, exposure 1 and actual
WorldLighting. The reference uses the 564f00e renderer with this fixture.
Coverage here means the fraction of **all** effects pixels with linear GI
luminance above 0.00001. The output measurements use the same patch of
the nearest model (x=280..318, y=227..258) in 8-bit display space.

| Tier | Mean linear GI before → after | Coverage before → after | Model median luma off / before / after |
| --- | --- | --- | --- |
| Very High | 0.00241 → 0.00673 | 48.4% → 67.5% | 93.3 / 98.1 / 100.8 |
| Ultra | 0.00215 → 0.00683 | 51.3% → 68.8% | 93.3 / 95.7 / 101.0 |

Both quality levels passed the GPU ray checks for apertures, thin walls,
source colors, directional light and partial updates. The unilluminated
back of a wall with sky on its far side returned zero in the normal ray test.
This is a local correctness check. No GI performance acceptance is claimed.

## Reproduce on the target GPU

Build from the repository root:

```bash
cmake -S . -B build-local -DCMAKE_BUILD_TYPE=Release
cmake --build build-local --target vulkan_gi_benchmark vulkan_gi_smoke -j2
./build-local/vulkan_gi_smoke assets /tmp/gi-smoke
./build-local/vulkan_gi_benchmark assets /tmp/gi-optimized
./build-local/vulkan_gi_benchmark assets /tmp/gi-reference --reference
```

Defaults are **2560×1440**, 120 warmup frames and **600 measured frames** per case.
Run the two commands consecutively with other GPU workloads closed. Target machine:
RTX 5070, Ryzen 9700X, 32 GB DDR5. Neither renderer demo invokes the gameplay FPS
limiter; the window requests immediate presentation. If unavailable, the renderer
logs that presentation may still constrain CPU frame time.

`--reference` disables checkerboard reuse and conservative hierarchical skipping,
keeping the enhanced gains, traversal safety limits and other settings equal. It
isolates these optimizations, rather than claiming to recreate a previous binary.
For a historical comparison, build the earlier commit separately with its matching
shader assets. Never mix old binaries with new uniform layouts/shaders.

Use `--scene colored-room|cave-entry|thin-wall` and
`--tier high|very-high-off|very-high|ultra-off|ultra` to select a case; both default to `all`.
`--width`, `--height`, `--frames` and `--warmup` allow diagnostic runs. Fewer than
600 frames, software Vulkan, and smaller resolutions do not establish target-GPU
acceptance. A warmup that leaves pending source/plane work fails explicitly.

## Evidence and interpretation

- `summary.csv`: CPU frame and GPU frame/screen/injection/composite median, P95,
  P99. A missing GPU series is **-1**, never a measured zero.
- `*-frames.csv`: CPU cache/coarse/packing/wait phases, delayed GPU submission IDs,
  upload bytes and pending work. GPU queries use existing fences without an added
  per-frame wait. Their rows refer to an earlier submission, not the CPU row's
  frame; use submission IDs when investigating spikes.
- `*-metadata.txt`: actual GPU/driver, image count, resolution, warmup and mode.
- `*.ppm`: complete postprocessed Vulkan screenshots, captured before presentation
  after measurement. All comparisons use exposure 1.0.
- `*-lighting.csv`: mean linear GI RGB, peak luminance and lit receiver counts.

The three fixed camera positions exercise colored walls and two differently colored
sources, an enclosed room/cave entrance, and an emitter hidden behind a one-block
wall. Compare Very High against **very-high-off** to isolate GI. Comparing High
against Very High also includes differences in AO, reflections and other preset
budgets. Keep wall and emitter hues, avoid clipped highlights, silhouettes/black
halos, persistent checker patterns and stale light after edits.

The target is at least **40% less median steady-state GI screen+injection GPU time**
against the full-trace reference, with lower total-frame P95/P99. This is an
acceptance target, not a claim that every scene or GPU has met it. Hardware tests
are required before reporting an RTX 5070 gain. Real startup, GPU ray/pixel tests
and CTest establish correctness independently of this performance target.

## Local diagnostic result (2026-10-03)

Sequential 600-frame runs on **llvmpipe / LLVM 21.1.8 at 256×144** measured:

| GPU phase | Full-trace reference | Optimized | Reduction |
|---|---:|---:|---:|
| GI screen median | 111.411 ms | 73.3275 ms | 34.18% |
| Total frame median | 127.239 ms | 89.016 ms | 30.04% |
| Total frame P95 | 144.026 ms | 104.269 ms | 27.60% |
| Total frame P99 | 156.214 ms | 114.189 ms | 26.90% |

This software result is below the 40% target and does not establish RTX 5070 /
1440p performance. The pixel-checker version reduced the same software GI median
by only 18.6%; coherent 8×8 tile refresh was retained after the comparison.
CPU frame values include ordinary fence/presentation waits; the separate cache,
coarse and packing columns identify CPU work.
