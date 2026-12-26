# Performance profiling

Use **Settings → Performance** from the main menu to choose a capture mode, toggle the live chart, export recent samples or run a benchmark. During single-player play, use **Pause → Settings → Performance** for capture controls. Back returns to Settings, including after a manual benchmark. The entry is unavailable during LAN play and while a benchmark is running. The original F3 simulation panel and F9 exports remain available. The chart respects reduced debug information.

## Choosing a measurement

Export a capture to see FPS, mean, minimum, maximum, P95 and P99 for
retained frames. Percentiles use nearest rank. Frame time includes the limiter.
For example, a 60 FPS limit allows about 16.7 ms per frame. If a frame spends
10 ms working and 6.7 ms waiting for the limiter, inspect the work column
before attributing that time to simulation or rendering.

Use the focused tools when you need a narrower experiment. They exercise workloads outside the gameplay recorder.

| Question | Tool |
| --- | --- |
| Which frames stall during actual play? | Performance menu or `--perf` |
| Which blocks are waiting for an update? | F3 and [F8/F9 event and pressure exports](block-updates.md#simulation-diagnostics) |
| Does a scheduler replay produce the same result? | `simulation_benchmark --check` in CTest |
| How fast is terrain generation in isolation? | [terrain_benchmark](development.md) |
| How much do model batching and animation cost? | `tools/model_benchmark.py` and the renderer demo |
| How does GI affect the fixed renderer scene? | [vulkan_gi_benchmark](gi-performance.md) |

## Capture a hitch

1. Leave **Basic** on during play. Pause soon after a hitch and export recent samples. Export before switching modes or starting a benchmark, since both reset the history.
2. Open the saved **index.html** locally. Compare frame time, limiter time, simulation time, tick progress, terrain waits and the task backlog. A stationary tick counter alone is normal between 20 Hz updates.
3. Reproduce the hitch in **Detailed** for simulation phases and CPU/GPU rendering timings. Choose **Trace** before the reproduction to record instrumented thread activity. Load **trace.json** in Perfetto to follow tasks from enqueue to dispatch and inspect nested worker scopes. For terrain stalls, expand `stream.prepare` to distinguish chunk requests, generation handoff (including `stream.lighting`) and entity synchronization (including `population.initial`). Trace does not recover earlier events.
4. Use **Off** as an overhead control. An Off benchmark records the run description, elapsed time and frame count without a frame series. Normal gameplay in Off skips new frame collection. Existing engine timing and logging remain in place.

Basic keeps up to 3,600 recent frames. Benchmark runs retain up to 120,000 recent frames plus a separate series sampled about once a second for up to 14,400 samples. Inspect the whole-run view for endurance trends. Trace accepts up to 262,144 events per capture. Contention or a full buffer can drop events. Check the counters before interpreting a missing interval. Switch modes to reset a full trace. Tracing and the live chart add work, so match these settings across runs.

### Investigate terrain and rendering delays

- In **Flight**, separate waits at tick zero from those after movement starts.
  Compare the load interval as well. When the simulation radius exceeds the
  view radius, single-player loading can overlap visible mesh preparation
  with work on the initial simulation area. Movement can request the leading
  edge of the next simulation area before crossing a chunk boundary.
  A terrain-wait frame includes rendering and any limiter time.
- Check `population.prepare` under `cache.read` for background village
  placement queries. `population.initial` measures the main-thread merge,
  including synchronous queries when the chunk has no prepared result.
  Work completed during loading is outside the measured Flight trace.
- In **Vista**, match render distance, LOD, quality, MSAA and GI. Compare GPU
  frame and GI screen time separately. The Vulkan draw count excludes tiles
  that fall entirely outside a grid-aligned LOD band. The selected tile count
  also includes tiles kept ready for movement.

## Repeat a single-player workload

Desktop examples assume `minecraftc` is on the search path. Otherwise use the
[executable path for your platform](building.md). Scene names are case-sensitive.
The defaults are Quick and Basic.

~~~sh
minecraftc --perf=Flight --perf-trace
minecraftc --perf=Still --perf-standard
minecraftc --perf=Edits --perf-stress --perf-detailed
minecraftc --perf=Still --perf-off
~~~

Command-line runs export and exit. For a manual run, open **Settings → Performance** from the main menu, choose a scenario and workload, then start the benchmark. Escape or a tap stops a run early. Interrupted runs are labeled. Keep the app foregrounded. Each run uses seed 4271 in a separate benchmark catalog. New benchmark worlds are removed after normal completion. A forced exit may leave a temporary world under the private performance/worlds directory.

| Scenario | Workload |
| --- | --- |
| Load | Create a new world and reopen it with the game cache. Record the two waits separately. |
| Still | Keep a fixed view at spawn. |
| Flight | Move the player 1.5 blocks per simulation step along positive X above spawn. |
| Vista | Rotate with terrain LOD and 10, 12 or 16 chunks of near terrain. |
| Village | Place a platform with 24, 48 or 96 villagers. |
| Circuits | Toggle 4, 8 or 16 redstone sources by lamps alongside flowing water. |
| Edits | Toggle 16, 32 or 64 blocks each step. |
| Endurance | Rotate continuously and edit blocks once per 20 steps. |

Quick, Standard and Stress run 100, 600 and 1,800 scripted steps respectively. Endurance uses 1,200, 12,000 and 72,000 steps. Real duration depends on simulation progress. Quick validates the workflow and cannot establish long-term stability. The initialization measurement starts during application construction and includes the startup animation. A fresh game world may still benefit from operating-system caches.

## Retrieve and compare results

- On desktop use the performance directory under the game data root. A launch directory with a saves folder selects the legacy data root. The menu shows the directory name after export. The logger also reports the full path.
- Android uses the application external files directory when available. For a USB-connected development device, use the following command.

~~~sh
adb pull /sdcard/Android/data/io.github.SafeFain.MinecraftC/files/performance
~~~

- On iOS look for performance in the app's Documents folder in Files. Both mobile paths fall back to private application storage when the preferred folder is unavailable. Copy the files to a desktop browser for offline analysis if the mobile preview blocks scripts.

Open the first run's index.html, then add compatible run.json files in chronological order. The table compares the last run against the first. The charts show frames, distribution, per-run medians and longer trends. Compare like workloads on the same device and driver with matched settings, plugins and cache conditions. Repeat measurements and inspect variation. The report makes no automated regression decision. The standalone model benchmark retains its existing policy.

Frame duration covers work through the end of the limiter. CPU wait and GPU execution can overlap. Stage durations nest inside parent intervals. GPU timestamps are paired with their original submission. Unsupported or still-pending readings are null and excluded from statistics. Memory is sampled twice per second. RSS, Vulkan allocations and estimated active block/light storage can overlap and must not be added together. Report files remain local and include device metadata. Review files before sharing.

## Report files and instrumentation

Each export creates a separate directory. Keep the files together when
comparing runs. The HTML report embeds its own run and works offline.

| File | Contents |
|---|---|
| `index.html` | Frame charts, distributions and a local file picker for comparisons |
| `run.json` | Schema 1, run label, ordered `columns`, recent `rows`, sampled `trend`, `lostFrames` and `lostEvents` |
| `trace.json` | Written when there are trace events. Timed scopes and linked enqueue/dispatch events use microseconds. |

Use `columns` to interpret the arrays in `rows` and `trend`. A missing value is
`null`. The viewer requires the same schema and ordered column list. The frame
buffer discards the oldest rows at capacity. Trace events can be lost when the
buffer is full or its lock is busy. A gap in a trace alone cannot establish
that a worker was idle.

The [application frame loop](../src/app/Application.cpp) records input,
simulation, scene, UI, presentation and limiter durations. Detailed and Trace
add the resumable simulation phases from [PerformanceStages.h](../src/debug/PerformanceStages.h).
Multiple slices can contribute to one phase in a frame. [PerformanceTrace.h](../src/debug/PerformanceTrace.h)
links queued tasks to workers and changes the capture epoch on reset.
[PerformanceReport.h](../src/debug/PerformanceReport.h) pairs delayed GPU
timings with submission IDs and serializes the report. For a new metric,
keep the sample, column name, units and missing-value handling aligned.

`LOD draws` in the frame series counts submitted terrain LOD entries. The GPU
can draw fewer after culling. `Scenario step` and player X/Z are benchmark
fields. Ordinary play omits the benchmark coordinates. The F9 CSV files are
separate [simulation diagnostics](block-updates.md#simulation-diagnostics).
