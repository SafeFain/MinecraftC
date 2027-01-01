# Test contracts and execution

Run commands from the repository root with a configured build directory.
Follow the [local validation rules](development.md#validation-and-tools).
Start with named scenarios for a narrow change.

## Finding a focused scenario

Several scenarios share one executable. Use the registered CTest name to
select the scenario and supply its asset paths and fixtures automatically.
For example, the enchantment command and workstation cases use this sequence
in a configured desktop build.

```sh
cmake --build build-local --config Release --target session_flow_tests
ctest --test-dir build-local -C Release -N -R '^enchantment_integration$'
ctest --test-dir build-local -C Release -R '^enchantment_integration$' --no-tests=error --output-on-failure
```

Check the preview against the expected names. `--no-tests=error` catches an
empty selection, but a partial match can still miss a test. If a scenario is
missing, check the build configuration and registrations before reporting coverage.

| Change | Registered examples |
|---|---|
| Host tick budget, input order and continuation | `session_tick_scheduling_and_input`, `gamerule_integration`, `game_session_flow` |
| Deferred host events, overflow and multiplayer ticks | `lan_host_event_queue`, `lan_multiplayer_simulation`, `lan_gameplay_authority` |
| Chat identity and throttling, command selectors, tick completion, snapshots and event filtering | `session_host_ownership_and_effects`, `game_session_flow`, `lan_game_replica` |
| Guest profiles, LOD scheduling, window revisions, dimension teardown, checkpoint isolation and tick/save effects | `session_host_ownership_and_effects`, `redstone_lan_atomic_motion` |
| Command parsing and host execution | `cheat_gamemode_command_parsing`, `game_session_flow`, `gamerule_integration` |
| Equipment and orbs | `enchantment_integration`, `experience_integration` |
| Input profiles and UI routing | `client_settings_bindings_and_inventory_gestures`, `application_input_routing` |
| Replica travel and recovery | `lan_replica_stream_lifecycle`, `lan_game_replica`, `lan_lod_subscription_replacement` |
| Snapshot publication and retry | `game_session_flow`, `survival_progression_persistence_and_recovery` |
| Replication and motion | `lan_gameplay_authority`, `lan_game_replica`, `redstone_lan_atomic_motion` |
| Adapter use and module ownership | `api_dependency_boundaries`, `module_dependency_boundaries` |

See [test registrations](../cmake/MinecraftCTests.cmake) for the owning
targets and [simulation workloads](block-updates.md#reproducing-simulation-workloads)
for timing and replay tools. A performance report describes a workload.
A regression scenario checks a particular contract.

## Broader coverage

After building the relevant targets, preview a label and check the list
against the affected behavior.

```sh
ctest --test-dir build-local -C Release -N -L worldgen
ctest --test-dir build-local -C Release -L worldgen --no-tests=error --output-on-failure
```

`fast` is optional broad feedback. It excludes expensive asset regeneration,
terrain and GPU checks. Labels such as `slow`, `assets`, `worldgen`, `integration`
and `vulkan` overlap and can omit related scenarios. For example, changes to
cave generation need `cavegen_determinism_and_boundaries` even though it falls
outside `worldgen`. Every test has an explicit timeout.
Audio engine checks and Natural manifest/coverage checks are separate from their
complete regeneration tests, so the fast subset still exercises those components.

When a full local run is needed, build all targets first.

```sh
cmake --build build-local --config Release -j2
ctest --test-dir build-local -C Release --no-tests=error --output-on-failure
```

Desktop test builds register Vulkan readbacks by default. Explicitly configure
`-DMINECRAFTC_VULKAN_TESTS=OFF` for a CPU-only job and report the exclusion.
Linux CI runs them with Xvfb and Mesa Lavapipe. Windows/macOS
CI explicitly select CPU/package coverage. Locally the runner skips only when
there is no display and no Xvfb. Device, shader and readback errors fail. Vulkan
tests share the `vulkan_device` resource lock. Their runner has a 220-second
budget, including both default and Natural texture runs. CTest allows 240 seconds
so the runner can print a timeout diagnostic before the outer timeout.

## Files and failure diagnosis

`minecraftc_add_test` launches each invocation through `tests/run_test.py`.
Each child receives a unique short temporary root under `<build>/t`, independently
of inherited TEMP/TMP/TMPDIR. Working directories and explicit asset arguments are
preserved. This isolates legacy fixed-name fixtures and separate CTest processes.
Successful and skipped runs clean up; failed runs report and retain their root.
Directly invoking a test executable bypasses this isolation.

Filesystem-using C++ entrypoints report uncaught exceptions through TestSupport.
Filesystem exceptions include their operation, paths and OS error code. The test
runner separately identifies launch/directory errors as `INFRASTRUCTURE`, and
reports abnormal native exits by test name, decimal status and hexadecimal code.

A failed assertion does not automatically establish a production defect. Triage
must state which of these the evidence supports:

- Production violates an unchanged public behavior, compatibility or resource contract.
- The requirement intentionally changed; update its documented contract and tests together.
- The test overconstrains implementation, content order, tuning or wording; replace it
  with an assertion that still detects the original fault.
- Infrastructure prevented execution; repair the fixture/environment and rerun. Do not
  describe an access-denied crash or skipped GPU check as a passing assertion.

Record expected/actual behavior, the smallest reproducer and the failing command.
Do not change production just to satisfy an incidental snapshot, add sleeps/retries
to hide races, or claim a full run passed after only isolated reruns passed.

## Before adding or rewriting a test

Include these answers in the review or scenario comment:

| Question | Required evidence |
| --- | --- |
| What contract is protected? | A public behavior, format/protocol, ownership, bounded-work or generation invariant. |
| What fault can it detect? | A concrete broken behavior; use a mutation/negative control for coverage guards. |
| Is it already covered? | Name existing scenarios and explain the distinct gap. |
| Does it survive implementation changes? | Avoid private fields, container order, authored counts, shader source text and translation wording. |
| What does it cost? | Isolated fixtures, bounded waits, a suitable label/timeout and measured execution time. |

Exact assertions are appropriate when the number is the contract: frozen serialized
IDs, packet bounds, specified combat formulas, a fixture's round-trip cardinality,
or duplicate resource submissions in a controlled one-object scenario. Explain the
reason. A content catalog must instead prove membership, uniqueness and semantic
classification. It need not freeze where an item appears or how many items a tab has.
Test authored asset mappings against their metadata and controlled remapping fixtures.
Pure Arabic shaping fixtures test an algorithm; shipped translation sentences may
change without invalidating that algorithm.

## Coverage guard decisions

- API boundary scanner regressions introduce forbidden dependencies in `.cpp`,
  `.inl` and `.inc`, then verify CLI failure and useful locations. Comment/literal
  fixtures must pass; adapters have exact ownership rules. File-wide baseline
  exceptions are rejected. This is a lexical guard, not a C++ name-resolution proof.
- Natural GPU checks render independent default/enabled runs with the same scene,
  fixed lighting and an unchanged empty background. Opaque terrain, translucent
  terrain, dropped items, held tools and UI icons are isolated so one working
  consumer cannot hide another missing override. Changes require more than stray
  pixels; harness mutations verify each missing consumer is rejected.
- UI readbacks repeat unchanged controls, require a visible changed area in the
  expected region and reject changes outside it. HUD/orbs, glint and falling anvil
  are isolated. Synthetic negative controls cover missing draws, single pixels,
  unrelated draws, unstable backgrounds and invalid capture sizes. Registered
  Heaven grading is intentionally subtle: it uses exact stable controls with a
  multi-pixel change requirement rather than a screenshot snapshot.
- VulkanDiagnostics declares CPU-value capture/ray operations and history validity.
  Implementation and GPU ABI assertions live in the Vulkan adapter. The boundary
  guard rejects renderer-internal includes from both source and test drivers.
  Particle shader time can be frozen/reset for reproducible diagnostic captures;
  ordinary rendering keeps the presentation clock.
- Application loading checks progress bounds, monotonic completion and readiness,
  independently of progress weights and cache directories. Public LOD tests cover
  exact-cache deferral/resumption. Localized strings are compared with authored
  dictionaries/overrides; controlled grammar and Arabic fixtures test algorithms.
- One-chunk upload counts remain intentional ownership/deduplication guards:
  stale mesh work must not acquire GPU resources and each live replacement has
  one owner. They do not freeze a global streaming or content inventory.
- LAN LOD subscription identity/revision handling lives in the runtime-owned
  `LodSubscriptions` component. Controlled completion events test cancel/re-add,
  duplicate work, invalidation, backpressure and range pruning without sleeps,
  session friendship or a fixed global worker budget. Two compiled fault variants
  confirmed rejection of stale identity and premature pending-work release.
- LAN replica and plugin-generator LOD tests observe real mesh uploads and render
  submissions. Reference meshes come from public generation/mesh contracts;
  drivers no longer read resident tile/replica containers or write LOD selections.
  Exact cache reuse across approximation revisions, negative-coordinate cold edits,
  material replacement and coarse removals retain end-to-end coverage. Transient
  client cleanup compares the owned fixture's file set, not cache subdirectory names.
- Overworld terrain, structure placement, ore behavior, ecology/blueprints and
  mesh/material/light handoff run as separate CTests. Historical terrain fault
  seeds and region/singleton boundary comparisons are retained. The focused lapis
  case protects both host variants and the buried-only exposure gate at the four
  chunks adjoining the origin; full-generation equivalence covers determinism.

## Coverage ownership

- Weather unit checks own seeded state and precipitation. Command/rule integration
  owns `/weather`, paused weather and sleep behavior; SaveStore tests own weather
  round trips. Repeating all three in WeatherTests would duplicate coverage.
- ModelAsset tests own hierarchy composition, weight normalization and named clip
  lookup. ModelAnimation tests own interpolation/pose sampling. Registry tests own
  resource reuse and fallback events; event crossing is derived from the published
  action definition, with authoritative timing independently covered by combat tests.
- Multiplayer simulation checks multiple actor views and targeting/independent
  dimensions. AI tests own navigation/fairness; combat timing tests compare real,
  null and absent presentation and inject misleading presentation timings. These
  protect different integration failures.
- Catalog operations and staged recovery transactions are separate CTests.
  Recovery progress is driven to a deadline; it does not assume 100 internal steps.
- The no-plugin Nether scenario verifies absent optional registries and unavailable
  Heaven, in addition to running native generation. It is no longer only a missing
  fixture argument.
- Heaven comparisons use [frozen v9 sources](../tests/reference/heaven_v9/README.md).
  Preserve the original manifest and compare boundary writes after application.
  Avoid deriving the expected result from the provider under test.

## Composition, isolation and failure handling

Session scenarios supply real workers, transports, dimension and guest factories
through GameSessionServices. Normal application construction still owns its
collaborators. Factories transfer ownership; external services must outlive the
session. Tests observe the collaborators they supplied and invoke actual loading,
interaction, save, fishing, portal and network operations. No GameSession, World or
LodTerrainSystem test friendship, private container getter or injected completion
queue remains. Live-world scenarios must not reload metadata as a state-setting
shortcut: that destroys inactive dimensions and transient entity IDs. Beds/anchors
use real interactions, and Heaven safe positions use a grounded save.

Faulted room closure forwards the original plugin fault to connected clients
while refusing profile/metadata writes. A generic socket-close message must not
erase that diagnostic; the LAN integration exercises this public shutdown path.

Nonblocking network and streaming integration needs condition polling. Use a real
deadline and a short scheduling yield, or a worker barrier when the test controls
the work. Simulation tick counts are virtual time, not wall-clock sleeps. The
30 ms platform test releases a deliberately held sharing lock to exercise transient
atomic-replace retry behavior; it does not guess when a background operation ended.
