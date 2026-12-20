# Combat and streaming validation

Local development on the v2.20.2 source tree, starting from commit
`7a2f0ef80c87f417c4ff64d71efe4f79bcba6cd1`. The full and standalone demo
builds use the same C++17 and OpenGL 3.3 requirements as v2.20.2.

| Release executable | Baseline SHA-256 | Candidate SHA-256 |
| --- | --- | --- |
| Full | `84a11fb7656380e386e40ab33d40f54f31fc0dc4d0be3be84f2f721d73c7dbdf` | `8ac3e0a1da1130a9d3268cd26e6679bbbee7fc28a70328adefe5ece3112f4962` |
| Demo | `caebfbe53f58945a45351233184f2e32e064420a8583fb237e5a5a1285aad3d5` | `38917c2c5064f48e6ee59020736fcd6317d82f44fe88498acf0779e7d60c2172` |

The source overlay digest is
`411d65f74f5b44f21f0362c52ce9f1f61dae5b14f260ca4ddccb135639551f72`.
The per-file and driver fingerprints are in
`build/combat-engine-20261121/provenance.json`.

## Gameplay

- A Pillager commits to a 0.34-second windup, then checks the target's range,
  direction, terrain cover, and teleport revision. The strike reaches 1.65
  blocks and has a 1.10-second recovery. A frontal shield can block it. An axe
  hit interrupts the windup. A successful strike pushes the player back.
- Raiding, outpost, dungeon, and relic-encounter Pillagers use the same
  tactics. They pursue a last-seen target using loaded terrain, take short
  detours around low obstacles, avoid unsafe footing, and head home outside
  their pursuit limits. Two detour searches are admitted per survival update,
  with at most 88 expanded nodes per search and fixed scratch storage.
- Shared melee targeting uses the first hit surface, including a consistent
  upright Pillager hitbox. Terrain wins when it obstructs the hit. Existing
  weapons, damage, durability, rewards, and four billboard mob definitions
  remain compatible. The original billboard attack simulation and arrow
  integration use their existing rules.
- Combat windup and route data are transient. No item IDs, checkpoints,
  generator versions, or entity record layouts change.

![Native Pillager ready, windup, and recovery frames](combat-streaming/pillager-stages.png)

## Engine changes

- Streaming workers synchronize shutdown and active worker limits with the
  condition-variable predicates. A partial worker-pool startup joins any
  threads it created. Generation publication and camera-center invalidation
  share one lock. Mesh workers drop completions from unloaded chunks and reset
  epochs before they reach the upload queue.
- An unsupported packed terrain vertex leaves the previous uploaded mesh
  intact, emits a bounded diagnostic, and allows another attempt after the
  chunk revision changes. An unexpected worker exception is reported to the
  main thread through the existing game error path.
- Idle generation avoids queue locks, sorting, and wakes after it has
  considered the full radius. Mesh priority scores are computed once per
  candidate outside the worker mutex, with scratch capacity reused between
  frames. Streaming still uses the existing admit and upload budgets.
- Villager and Pillager instances use an OpenGL vertex array initialized once.
  The combat particle vertex layout is also initialized at renderer startup.
  Shader handles and partially created renderer resources are released on
  initialization failure. Billboard rendering reuses its local sunlight
  sample, and targeting reuses the camera's terrain hit.
- Input skips invalid GLFW key values below Space. Native baseline polling
  generated exactly 128,000 errors in 4,000 polls. The candidate generated
  zero. This is an input-polling reproduction, which measures a small part of
  a gameplay frame.
- The compatibility checkpoint call `Checkpoint::commitAsync` finishes on
  its owning thread and returns a ready future. This avoids waiting for locks
  held by the caller while the legacy batch retains ownership of its staged
  paths. Production autosave continues to encode immutable snapshots with
  `commitSnapshotAsync`.

The v2.20.0 review's proposed cross-thread transfer of writer mutexes would
violate thread ownership. The village reload report also described saved
chunks as resident terrain. Current `.vxw` loading reads edit overlays and
regenerates local terrain and structure plans before applying them. The
current evidence did not justify synchronous structure queries in NPC code.
Terrain occlusion already checks GPU query readiness. The building slicing
arrays are sized from the geometry box capacity, which makes the proven bounds
explicit. Automation tick arithmetic was outside the measured hot paths.

## Measurement method

Windows x64, MSVC Release, Core i7-14700F with 28 logical processors, 32 GB
RAM, Radeon RX 9060 XT. The same seed (20260917), natural village fixture,
fixed 60 Hz simulation, effect presets, and zero VSync setting are used in
each village comparison. Every compared driver links its own production
objects. Frame records include work, wall interval, input, simulation, elapsed
work through the pre-swap boundary, and asynchronous GPU query samples.
Presentation is the difference between elapsed active work and the pre-swap
timestamp and includes driver work at the tail of the frame.

The comparison runner retains the raw frame records, executable SHA-256
values, matched geometry and resident chunks, and mean, median, p95, and p99
for each run. Frame limiting is measured in the wall interval. The hidden
window and desktop driver make this a controlled comparison of this machine.

### Matched village frame timings

Work times below include presentation and exclude the fixture's limiter.
The RD8 comparison has two 480-frame runs per variant in reversed order.
Both presets rendered a median 403,562 triangles over 197 resident chunks in
all runs. Ordered pairs below are baseline → candidate, in milliseconds.

| RD8 case | Mean work | Median work | p95 work | p99 work | Median pre-swap | Median GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Low, run 1 | 4.217 → 4.193 | 4.233 → 4.107 | 7.418 → 7.359 | 7.855 → 7.879 | 0.289 → 0.267 | 0.168 → 0.168 |
| Low, run 2 | 4.384 → 4.288 | 4.350 → 4.238 | 7.615 → 7.360 | 8.780 → 7.912 | 0.325 → 0.266 | 0.172 → 0.165 |
| Medium, run 1 | 4.398 → 4.338 | 4.332 → 4.386 | 7.483 → 7.513 | 8.001 → 8.074 | 0.350 → 0.342 | 0.204 → 0.206 |
| Medium, run 2 | 4.288 → 4.360 | 4.308 → 4.324 | 7.432 → 7.463 | 8.039 → 7.936 | 0.320 → 0.309 | 0.206 → 0.206 |

Low median pre-swap work fell in both repeats by approximately 8% and 18%.
Medium pre-swap medians fell by approximately 2% and 3%, with active-work
medians slightly higher. The capped wall-frame medians remained between 16.98
and 17.03 ms. Presentation accounted for most elapsed work on this desktop.
The comparisons support a Low foreground improvement on this fixture. The
Medium active-work regression reported against v2.20.1 remains open.

The scaling runs have 300 frames per variant. RD32 and RD64 were still
streaming. Their resident triangles varied, so treat differences as observed
workload results.

| Preset / RD / villagers | Work mean / median / p95 / p99 (ms) | Median GPU (ms) | Median RAM (MiB) | Median resident chunks |
| --- | --- | ---: | ---: | ---: |
| Medium / 16 / 30 | 4.315 / 4.222 / 7.449 / 7.886 → 4.357 / 4.292 / 7.484 / 8.109 | 0.503 → 0.505 | 353.3 → 354.1 | 797 → 797 |
| Medium / 32 / 30 | 9.285 / 8.915 / 12.835 / 24.647 → 9.420 / 8.966 / 13.163 / 25.941 | 1.112 → 1.127 | 542.5 → 544.7 | 2,315 → 2,345 |
| Low / 64 / 30 | 9.182 / 8.783 / 13.309 / 24.002 → 9.228 / 9.061 / 12.903 / 23.756 | 1.107 → 1.109 | 547.3 → 550.3 | 2,365 → 2,377 |
| Medium / 8 / 4 | 4.219 / 4.149 / 7.284 / 7.659 → 4.235 / 4.188 / 7.248 / 8.078 | 0.209 → 0.209 | 277.9 → 279.0 | 197 → 197 |
| Medium / 8 / 60 | 4.461 / 4.511 / 7.522 / 8.152 → 4.428 / 4.352 / 7.600 / 8.008 | 0.206 → 0.205 | 278.9 → 280.0 | 197 → 197 |

RD32 median triangles rose from 3.98 to 4.03 million. RD64 was close at
4.118 to 4.121 million. With 4, 30, and 60 villagers, median NPC update cost
was approximately 0.003, 0.020, and 0.043 ms before and 0.003, 0.021, and
0.046 ms after. The raw CSVs include GPU, input, and wall-frame distributions
in `verified-pacing-rd8` and `verified-pacing-scale`.

### Native flight and teleport

The full Release executables ran an uncapped V24 traversal with simulation
distance 8. Each pair used the same 20-second initial stream, four seconds of
high-speed spectator flight, eight seconds to recover, and a 20-second
post-teleport stream. The flight direction and teleport destination were
scripted. Timing is elapsed frame work, including presentation. This is one
pair per configuration.

| RD64 phase | Mean (ms) | p95 (ms) | p99 (ms) | Worst (ms) |
| --- | ---: | ---: | ---: | ---: |
| Initial stream | 3.164 → 3.154 | 6.855 → 6.697 | 9.523 → 9.450 | 33.107 → 38.796 |
| Flight | 6.401 → 6.272 | 8.678 → 8.500 | 21.728 → 18.734 | 32.974 → 21.870 |
| Recovery | 6.727 → 6.748 | 8.904 → 8.915 | 23.160 → 19.773 | 29.890 → 23.071 |
| Teleport | 2.619 → 1.277 | 6.117 → 5.368 | 7.392 → 6.836 | 541.891 → 170.782 |

RD64 still had streaming work at the end of the eight-second recovery
(12,717 → 12,680 chunks resident). During flight, generation throughput was
328 → 335 chunks/s and meshing throughput was 473 → 477 chunks/s. The mean
streaming-stage time during that phase was 4.694 → 4.638 ms. Both recovery runs
allocated about 4.5 GiB of terrain-buffer capacity. Sparse memory sampling
recorded peak working sets of 1,591 → 1,578 MiB and private bytes of
7,557 → 7,435 MiB. These differences include asynchronous residency variation.

The longest post-teleport stalls occurred in rendering or presentation in both
executables. Separate retirement peaks were 187 → 74 ms. The lower tail
observed in this pair is descriptive. An individual driver call can still
exceed the frame budget, and the phase does not isolate which change reduced
the longest stalls.

The RD16 proxy assigned the process four logical CPUs before worker startup
and selected the Low terrain-memory target in both runs. Its result applies
to this restricted desktop configuration.

| RD16 proxy phase | Mean (ms) | p95 (ms) | p99 (ms) | Worst (ms) |
| --- | ---: | ---: | ---: | ---: |
| Initial stream | 0.598 → 0.520 | 1.167 → 0.925 | 1.809 → 1.645 | 24.835 → 28.906 |
| Flight | 0.950 → 0.875 | 2.841 → 2.509 | 7.280 → 5.342 | 35.415 → 30.571 |
| Recovery | 0.607 → 0.605 | 0.875 → 0.894 | 1.493 → 1.512 | 17.359 → 17.582 |
| Teleport | 0.455 → 0.506 | 0.714 → 0.937 | 1.493 → 1.729 | 12.891 → 25.024 |

The queues drained after 4.28 → 4.24 seconds of RD16 recovery, with 892
resident chunks in both runs. The candidate had a lower flight tail and a
higher teleport tail. Flight throughput was 129 → 124 generated chunks/s and
84 → 76 meshed chunks/s. Process CPU use during flight was 8.63% → 9.18% of
the 28-logical-CPU host, while the recovery CPU use fell from 4.70% to 4.15%.
Peak sampled working set was 323 → 320 MiB. Terrain page allocations and
per-stage timing are in `verified-streaming-rd64` and
`verified-streaming-cpu4`.

## Automated and native verification

| Suite | Result |
| --- | --- |
| Functional stability | 15 groups passed, including villages, adventure, automation, farming, building, inventory, checkpoints, and a 24-relocation checkpoint stress fixture |
| Full and demo Release | 20 smoke groups passed, with no gameplay records in the demo profiles |
| Historical terrain | All 663 V1–V22 generator hash records matched per variant |
| Exact generator archives | All 495 V23 and all 738 V24 files matched per variant |
| Streaming error handling | Both variants retained the previous GPU mesh after a synthetic invalid packed vertex, uploaded a valid new revision, joined 24 idle pools, and reported an unexpected failure at the main-thread boundary |
| Extended relocation and save stress | The full build passed 64 rapid teleports with checkpoint and item-count verification after every move, followed by death-state persistence and world reload |
| Combat | Both variants passed 52 existing terrain-physics regressions plus new Pillager strike, cover, shield, axe, reach, tie, and detour checks |
| Native rendering | Both variants captured ready, windup, and recovery with no reported GL errors. Particle pixels at 0, 32, and 128 bursts matched the v2.20.2 baseline |
| Thumbnail export | Pinned Pillow 12.0.0 authoring and manifest verification passed. The 365 preview entries, native render hash, and exported asset bytes matched |

The focus-sensitive catalog click fixture failed during one concurrent native
run and passed when the same production candidate ran the functional suite in
serial. The demo visual and streaming fixtures enter the native stateless play
path. Raw logs and images are retained under `build/combat-engine-20261121`.

The 64-cycle stress used 350 ms of active streaming per relocation. Sampled
working set was 246 MiB at the first cycle, peaked at 302 MiB, and ended at
227 MiB. Terrain-buffer capacity peaked at 16 MiB. The trace is in
`verified-stream-stress-64/resource-cycles.csv`.

The crowded combat fixture times 180 survival updates at 60 Hz around a
loaded wall. It keeps the population fixed and admits at most two route
searches per update. These are candidate-only timings in milliseconds.

| Pillagers | Full mean / median / p95 / p99 | Demo mean / median / p95 / p99 | Searches across 180 updates |
| ---: | --- | --- | ---: |
| 8 | 0.017 / 0.006 / 0.084 / 0.147 | 0.015 / 0.006 / 0.052 / 0.115 | 44 |
| 32 | 0.028 / 0.013 / 0.114 / 0.140 | 0.028 / 0.013 / 0.110 / 0.131 | 57 |
| 128 | 0.062 / 0.046 / 0.171 / 0.200 | 0.064 / 0.045 / 0.167 / 0.200 | 57 |

## Remaining limits

- The Medium RD8 active-work regression and the RD16 proxy teleport tail
  remain open. A Windows ETW trace of CPU scheduling and presentation,
  paired with the existing GPU and retirement telemetry, would narrow down
  where the slow frames spend their time. Repeat the comparison on physical
  integrated graphics before changing quality presets.
- RD32 and RD64 streaming geometry still varies between timed runs. Longer
  runs with matching resident geometry would improve attribution of the
  steady-state cost. Terrain capacity measures application buffer allocations.
  The working-set samples reflect the whole process.
- Pillager detours are local and use loaded terrain. Long or maze-like routes
  can exceed the search budget and leave the Pillager waiting or returning
  home. Existing rewards and ranged encounters keep their v2.20.2 tuning.
- Native verification covers Windows. Linux, hour-scale soak tests, and
  dedicated CPU heap-allocation profiling remain untested.

## Reproduction

Build separate full and demo Release executables, then build each stability
driver against its matching object directory. Use a frozen v2.20.2 baseline
driver built with the same `tests/village_benchmark.inc` instrumentation.
All native game launches use disposable profiles with
`.voxel_test_sandbox` set under `build/combat-engine-20261121`.

```powershell
$evidence = 'build/combat-engine-20261121'
$old = "$evidence/baseline-driver/Release/StabilityDriver.exe"
$new = "$evidence/full-driver/Release/StabilityDriver.exe"
python tools/benchmark_frame_pacing.py --baseline $old --candidate $new --output "$evidence/pacing" --duration 8 --repeats 2 --case 0:8:30 --case 1:8:30
$oldGame = "$evidence/installed-release-baseline.exe"
$newGame = 'build/installed-release/Release/VoxelFrontier.exe'
python tools/benchmark_engine_v2181.py --phase streaming --baseline $oldGame --candidate $newGame --output "$evidence/stream-rd64" --generator 24 --repeats 1 --distances 64 --flight-seconds 4 --recovery-seconds 8
python tools/benchmark_engine_v2181.py --phase streaming --baseline $oldGame --candidate $newGame --output "$evidence/stream-rd16" --generator 24 --repeats 1 --distances 16 --affinity 4 --flight-seconds 4 --recovery-seconds 8
python tools/validate_visual_polish.py --phase functional --driver $new --output "$evidence/functional-rerun"
python tools/validate_visual_polish.py --phase generation --driver $new --demo-driver "$evidence/demo-driver/Release/StabilityDriver.exe" --output "$evidence/generation-rerun"
python tools/validate_visual_polish.py --phase release --full $newGame --demo 'build/standalone-demo-release/Release/VoxelFrontier.exe' --output "$evidence/release-rerun"
```
