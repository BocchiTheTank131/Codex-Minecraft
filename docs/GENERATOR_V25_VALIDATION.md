# Generator V25 validation (v2.20.3 candidate)

Local development build on top of commit
`7a2f0ef80c87f417c4ff64d71efe4f79bcba6cd1`, preserving the uncommitted combat
and streaming update documented in
[COMBAT_STREAMING_VALIDATION.md](COMBAT_STREAMING_VALIDATION.md). New worlds
default to Generator V25 (`LatestGeneratorVersion = 25`), while saved worlds
keep their stored generator version.

## Summary of V25 geography changes

- **`src/GeographicDiversity.cpp` (`coastV25`)**: Replaces V22–V24's broad
  continental field (`0.00034` broad / `0.00090` detail) with higher-frequency,
  multi-angle fields for V25 only:
  - `0.00066` broad continental field (`0.64` weight),
  - `0.00172` shelf field rotated ~20.5° (`0.36` weight),
  - `+0.024` land bias targeting interconnected continents (~61–67% land) and
    distinct, smaller ocean basins rather than giant percolating oceans,
  - `0.0040` near-shore bay/headland field rotated ~58° (`0.082 * coastal²`
    centered at `-0.038`),
  - monotonic $C^1$ rational shaping below `-0.04` (`-0.25 * d² / (d + 0.10)`)
    and above `+0.04` (`-0.26 * r² / (r + 0.10)`) to keep deep oceans and
    Mushroom Fields intact while preventing inland relief inflation.
- **`src/WorldAesthetics.cpp`**: Smoothly blends V25 coastal shelves into inland
  terrain across `continentalness` `[0.015, mix(0.090, 0.145, erosion)]` so
  eroded shores form walkable sandy beaches while low-erosion headlands rise
  into rocky bluffs, and calibrates the V25 `StonyShore` 64-block coastal-slope
  threshold to `11` (keeping V14–V24 at `6`).
- **`src/WorldGeography.cpp`, `src/RiverNetworkV22.cpp`, `src/World.cpp`**:
  Terrain and `drainageContinent()` sample the same `coastV25` potential; the
  V22 drainage cache keys by `(seed, coastModel)` so V22–V24 and V25 never share
  cached drainage nodes; `World::undergroundGenerator()` uses an independent
  V25 plan cache with V24 layout rules.

### Iterative tuning from measured evidence

- **Round 1 (provisional `0.00060` / `0.00154`, `-0.024` bias)**: Land share
  dropped to 48.7–55.5% (below V24's 51.9–61.9%), causing oceans to percolate on
  Seed 42 (58.0% largest ocean component at 46,080 blocks, worse than V24's
  35.4%) and stranding Seed 42's Survival spawn with only 50 reachable cells
  (512-block farthest overland path).
- **Round 2 (`0.00066` / `0.00172` / `0.0040`, `+0.024` bias, C¹ shaping)**:
  Raised land share to 61.1–66.5%, broke ocean basins down to 6.9–9.2% largest
  component share at 46,080 blocks, cut ocean crossings by ~55–61%, and restored
  815–1,050 reachable cells across all three seeds. However, `StonyShore`
  over-triggered (6.56% vs 3.21% `Beach`) because V25's steeper continental
  gradient tripped the V24 6-block slope threshold, and the deepest ocean trenches
  dipped to `Y = -20`.
- **Round 3 (final candidate)**: Softened deep-ocean shaping (`0.25 / (d+0.10)`)
  and inland compression (`0.26 / (r+0.10)`), widened the erosion-modulated
  coastal blend (`0.090–0.145`), and calibrated V25 `StonyShore` slope threshold
  to `11`. Beach-to-StonyShore ratio returned to `4.71% : 1.76%` (`2.68 : 1`,
  matching V24's `5.63% : 2.02%` = `2.79 : 1`) and ocean bathymetry returned to
  V24's `[p10=30, p50=49, p90=59, min=-11]` (V24: `[31, 49, 59, -12]`).

## Paired V24 vs V25 map metrics

Sampled across seeds `42`, `20260917`, and `123456789` at `512 × 512` grids
centered on `(0, 0)` (`30`-block spacing for 15,360 blocks; `90`-block spacing
for 46,080 blocks). All 12 maps include all `35 / 35` biomes.

### 15,360 × 15,360 blocks (30-block spacing)

| Seed | Ver | Land % | Coastline (blocks / km²) | Ocean dist-to-coast P90 | Land dist-to-coast P90 | Ocean axis crossing P90 | Largest ocean share | Land height P50 / P95 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 42 | V24 | 51.9% | 922 | 1,335 | 1,275 | 3,771 | 69.6% | 73 / 150 |
| 42 | **V25** | **61.1%** | **1,706** | **495** | **735** | **1,950** | **17.0%** | 77 / 160 |
| 20260917 | V24 | 57.2% | 856 | 1,155 | 1,755 | 3,840 | 31.4% | 81 / 182 |
| 20260917 | **V25** | **62.5%** | **1,703** | **495** | **855** | **1,881** | **22.9%** | 79 / 171 |
| 123456789 | V24 | 61.9% | 907 | 945 | 1,455 | 3,570 | 67.4% | 81 / 182 |
| 123456789 | **V25** | **66.5%** | **1,791** | **435** | **735** | **1,560** | **19.3%** | 77 / 177 |

### 46,080 × 46,080 blocks (90-block spacing)

| Seed | Ver | Land % | Coastline (blocks / km²) | Ocean dist-to-coast P90 | Land dist-to-coast P90 | Ocean axis crossing P90 | Largest ocean share | Weighted ocean area (M blk²) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 42 | V24 | 52.6% | 810 | 1,215 | 1,395 | 5,040 | 35.4% | 211.6 |
| 42 | **V25** | **63.4%** | **1,604** | **495** | **855** | **1,980** | **9.1%** | **23.8** |
| 20260917 | V24 | 54.9% | 842 | 1,125 | 1,485 | 4,680 | 28.3% | 150.6 |
| 20260917 | **V25** | **64.8%** | **1,587** | **495** | **855** | **1,890** | **9.2%** | **21.3** |
| 123456789 | V24 | 56.9% | 860 | 1,125 | 1,395 | 4,230 | 35.7% | 176.4 |
| 123456789 | **V25** | **63.9%** | **1,622** | **495** | **765** | **1,890** | **6.9%** | **20.0** |

Aggregate biome balance across all three 46,080-block maps:

- **V24**: `Beach + SnowyBeach` 5.63%, `StonyShore` 2.02%, `River + FrozenRiver`
  6.28%, `MushroomFields` 0.367%, land height `[p10=64, p50=78, p90=136, p95=165]`,
  ocean floor `[p10=31, p50=49, p90=59, min=-12]`.
- **V25**: `Beach + SnowyBeach` 4.71%, `StonyShore` 1.76%, `River + FrozenRiver`
  4.79%, `MushroomFields` 0.280%, land height `[p10=65, p50=79, p90=141, p95=169]`,
  ocean floor `[p10=30, p50=49, p90=59, min=-11]`.

### Comparison maps

![Seed 42 15,360-block V24 vs V25](generator-v25/seed-42-15360-comparison.png)
![Seed 42 46,080-block V24 vs V25](generator-v25/seed-42-46080-comparison.png)
![Seed 20260917 15,360-block V24 vs V25](generator-v25/seed-20260917-15360-comparison.png)
![Seed 20260917 46,080-block V24 vs V25](generator-v25/seed-20260917-46080-comparison.png)
![Seed 123456789 15,360-block V24 vs V25](generator-v25/seed-123456789-15360-comparison.png)
![Seed 123456789 46,080-block V24 vs V25](generator-v25/seed-123456789-46080-comparison.png)

## Spawn safety, coarse overland routes, and native captures

Both full (`164/164` checks) and demo (`140/140` checks) drivers verified
repeatable Survival spawns, dry solid footing, collision-volume safety, reverse
chunk-order invariance, cross-version V24/V25 cache isolation, and `.vxw`
save/reload generator preservation on all three seeds.

| Seed | Ver | Survival spawn `(x, y, z)` | Origin dist | Search ms | Reachable cells | Reachable biomes | Nearest other biome | Farthest path |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 42 | V24 | `(2048.5, 98.01, -255.5)` | 2,064 | 143.1 | 930 | 18 | 64 | 3,136 |
| 42 | **V25** | `(1279.5, 168.01, -767.5)` | 1,492 | 147.7 | 812 | 21 | 64 | 2,304 |
| 20260917 | V24 | `(2048.5, 166.01, -511.5)` | 2,111 | 141.1 | 986 | 20 | 64 | 2,816 |
| 20260917 | **V25** | `(-511.5, 106.01, -511.5)` | 723 | 133.7 | 875 | 13 | 64 | 2,816 |
| 123456789 | V24 | `(1796.5, 77.01, -1023.5)` | 2,068 | 138.7 | 470 | 12 | 64 | 2,176 |
| 123456789 | **V25** | `(-1279.5, 97.01, -767.5)` | 1,492 | 156.5 | 1,050 | 18 | 64 | 2,432 |

Native OpenGL screenshots were captured with `VoxelFrontier.exe --worldgen-test --preview-clean`
at `render_distance=16`, `master_volume=0`, and isolated marked profiles:

![Matched native V24 vs V25 coastlines](generator-v25/native-coastlines-v24-vs-v25.png)
![Native V25 ground-level Survival spawns](generator-v25/native-spawns-v25.png)

Visual inspection confirmed clean sandy beaches and snowy headlands, smooth
river mouths entering bays without shelf ledges, and grounded, tree-bearing
Survival starts with no clipping or submerged spawns.

## Historical V1–V24 parity, save compatibility, and previews

- **V1–V22 historical hashes**: `663 / 663` exact match in full and `663 / 663`
  exact match in standalone demo (`1,326 / 1,326` total) against
  `docs/generator-v23/historical-{full,demo}.csv`.
- **V23 exact frozen archive** (`tests/fixtures/v23-exact-v2180.zip`):
  `495 / 495` exact byte match in full and `495 / 495` exact byte match in demo.
- **V24 exact frozen archive** (`tests/fixtures/v24-exact-v2190.zip`):
  `738 / 738` exact byte and SHA-256 match in full and `738 / 738` in demo.
- **Production save integration** (`StabilityDriver --checkpoint-generator`,
  muted isolated profile): verified an explicit V24 world saves a verified
  checkpoint, reloads as V24 with its block edit preserved under the default
  v2.20.3 game, and a fresh world created in the same session defaults to V25
  (`{"verified_legacy_generator": 24, "default_generator": 25}`).
- **Offline inventory previews**: Rebuilt all 365 previews via
  `tools/generate_item_thumbnails.py --skip-build --driver ...` under pinned
  `Pillow 12.0.0`, refreshing the `src/World.cpp` input digest in
  `assets/inventory_previews.json` with **0 changed artwork output hashes**.
  `tools/generate_item_thumbnails.py --check` passed.

## Pre-audit candidate artifacts and checksums

These hashes identify the November geography test builds. The December release
includes additional fixes. Use the [release checksums](https://github.com/BocchiTheTank131/Codex-Minecraft/releases/download/v2.20.3/SHA256SUMS.txt)
for downloads and the [maintenance audit](MAINTENANCE_AUDIT_2026-12-20.md) for the final test results.

All binaries were built in Release x64 with Visual Studio 18 2026 (`VOXEL_STANDALONE=ON`),
verified to embed `135` RCDATA resources and file/product version `2.20.3`. The
local installer was compiled with Inno Setup `7.1.0` into a fresh local directory
without modifying `dist/` or existing v2.20.2 artifacts.

| Artifact | Size (bytes) | SHA-256 |
| --- | ---: | --- |
| `build/gen25-20261122/v24-baseline.exe` (pre-V25 full baseline) | 77,794,816 | `2c7bbbffb224edf8e983fc6fcc657f53543bed039f64497854e5887a4ff31467` |
| `build/installed-release/Release/VoxelFrontier.exe` (Full) | 77,795,840 | `f573e2d13a31faa9c5557bbbb9a919e411e87ff95c8886e6d44262ed5d3b13f9` |
| `build/standalone-demo-release/Release/VoxelFrontier.exe` (Demo) | 77,519,872 | `6ea5bb0248fb2d03b8acd789b21e07672754bff426f54716eefe32cce1ccf7b8` |
| `build/gen25-20261122/full-driver/Release/StabilityDriver.exe` | 78,605,312 | `345fa88b4c0020022ebf89e259e4b70e4fbe9fde51a40a16b26717e7d4bc04c7` |
| `build/gen25-20261122/demo-driver/Release/StabilityDriver.exe` | 78,439,424 | `c172124e40b3e832767e43d2526f2e7362257512d415d7586f44a51c66f85a31` |
| `build/gen25-20261122/package/VoxelFrontier-v2.20.3-Windows-Setup.exe` | 71,654,946 | `aa914750375fa0e8a1e439793b50ebdbffc1f55614ebd5e81f4513509bb572d5` |
| `build/gen25-20261122/package/VoxelFrontier-v2.20.3-Windows-Standalone.exe` | 77,519,872 | `6ea5bb0248fb2d03b8acd789b21e07672754bff426f54716eefe32cce1ccf7b8` |

Raw map payloads, metrics CSV/JSON, full-resolution BMP/PNG captures, parity
dumps, and thumbnail authoring logs remain under `build/gen25-20261122/round3/`
and `build/gen25-20261122/final-verify/`.

## Tested scope and remaining limits

- All automated launches used isolated `.voxel_test_sandbox` profiles with
  `master_volume=0` (full) or CPU-only test paths (demo); no real saves or
  installed games were touched.
- `--generation-routes` is a coarse 64-block grid elevation-step proxy, not an
  exact voxel collision pathfinder.
- Full-matrix audio-raising native smoke runs (`--checkpoint`, `--survival-smoke`,
  and interactive demo window smoke) were not re-run in this pass because they
  explicitly override profile gain or ignore profile audio settings and would
  require an isolated muted audio session.
- Performance benchmarks for V25 chunk streaming and full-game village/adventure
  gameplay beyond the map sampling (`~0.71–0.77 s` per 15k map, `~1.30–1.37 s`
  per 46k map, matching V24 within ~5–10%) were not re-benchmarked in this pass.
- No files were committed, tagged, pushed, published, or installed.
