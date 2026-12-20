# Voxel Frontier maintenance audit, 20 December 2026

The baseline was the local v2.20.3 tree on `7a2f0ef80c87f417c4ff64d71efe4f79bcba6cd1`,
including the unpublished combat, streaming and V25 changes. All evidence is local
under `build/audit-20261220/`. No installer, release or player profile was used.

## Corrections

| Area | Cause and fix | Evidence |
| --- | --- | --- |
| Save scheduling | A manual save waiting on a queued autosave reentered the synchronous save path and rotated the backup twice. The manual save now fulfills the queued request. | The original driver failed the generation-count assertion. The new one verifies both the latest time and the distinct earlier time from a verified recovery copy. |
| Staging | A second serializer could truncate a registered temporary file, return false and still leave the transaction committable. Staging now becomes eligible again only after the complete write and registration. | A rejected second write retains the original file. The transport suite also injected locks and process interruption and exercised 400 concurrent writes and 200 paired commits. |
| Recovery | Trailing and duplicate journal records could trigger rollback. Current and previous manifest checks disagreed on component names. A merged manifest could exceed the reader's 16-record limit. Recovery validates records before rollback, checks file status and limits, and handles a missing world.info during listing under a session reservation. | Targeted malformed journal, metadata replacement, manifest type, overflow and recovery tests. Normalized journal paths also avoid backing up the same file twice through relative and absolute names. |
| Settings | Partial numeric parses, out-of-range low key codes, and a failed list parse could silently override earlier settings. Use the strict parser, GLFW's polling minimum and a temporary list. | Malformed keys, flags and favorites alongside a valid field, plus 4,000 GLFW polls per variant. |
| Navigation | A loaded map could inherit a stale survey or refresh. Empty sparse entries could defeat duplicate detection. Clear the survey cache on successful load, reject empty sparse entries before assignment and wait without retrieving discarded results on destruction. | Reload, invalid input, fog of war, map identity, zoom and refresh tests. |
| Graphics | Weather, occlusion and terrain validation had separate shader cleanup paths. A failed second compile or failed link could leave objects allocated. Share the renderer's scoped shader creation and restore validation resources, framebuffer bindings, viewport and clear color on exit. | Forced shader failure followed by a successful eight-scene GPU comparison in both drivers. |
| Build and testing | Corrected 36 MSVC diagnostics involving bounded narrowing, signed comparisons, shadowing and unused values. Updated the CMake policy floor for the pinned dependencies. Marked sandboxes silence the final audio mix even when test fixtures change gains or demo settings are skipped. | Windows x64 Release developer, full and demo builds. No warning filters or gameplay tuning changes. |

## Verification

- The releases passed 11 full and 9 demo smoke suites. Demo profiles contained no gameplay records. All 17 functional suites passed, covering villages, adventure, inventory, physics, commands, checkpoints, streaming, automation, building, crafting, farming, input and graphics. The relocation fixture completed 24 checkpoint cycles and a reload.
- Both drivers matched 663 V1–V22 records, 495 frozen V23 files and 738 frozen V24 files **each**. V24/V25 continental checks passed 164 full and 140 demo assertions. The Game checkpoint fixture preserved V24 edits and used V25 for fresh worlds.
- Direct baseline and candidate exports of world, inventory, player, mobs and travel matched byte for byte. The offline Pillow 12.0.0 rebake matched all 365 previews and atlas bytes. Only six source fingerprints changed in the manifest.
- Six native scene captures matched the pre-edit full build byte for byte at seed 991. Each product also passed 480 internal scene comparisons including MSAA and viewport changes. Native weather and inventory screenshots were inspected. All 92 production source units were listed, all 135 embedded runtime resource paths resolved per variant, 832 PNG/JPEG files decoded, and 63 Python and 23 PowerShell scripts parsed.

### Performance

Surveying now skips rows outside the existing reveal circle, retains scan order and budgets, and allocates sample storage only on the first eligible pixel. Explicit refresh keeps its original scan. Clear weather with no visible lightning skips camera calculations. Compass rendering evaluates sine and cosine once per needle. Building connection updates skip an unused definition lookup.

The local survey harness linked the same Release objects, substituting the before or after Navigation.cpp. It compared 260 pixel planes per run (76 nonblank) across five scales and 13 positions, including off-map and negative coordinates, on seed 42 with V25. All 17,039,360 bytes per pair matched. Timing used a fully surveyed map with the completion shortcut deliberately reset, 4,000 calls per scale, seven alternating pairs after other workloads finished on an i7-14700F.

| Map scale | Original median µs per scan (range) | Updated median µs per scan (range) |
| --- | --- | --- |
| 0 | 17.98 (17.38–18.62) | 13.32 (13.18–15.69) |
| 1 | 17.48 (17.28–17.87) | 6.85 (6.67–7.48) |
| 2 | 17.47 (17.39–18.62) | 3.49 (3.40–3.76) |
| 3 | 17.50 (17.40–17.69) | 1.83 (1.78–1.99) |
| 4 | 17.52 (17.32–19.31) | 1.00 (0.98–1.10) |

These timings cover the forced scan only. They do not establish an FPS or memory improvement. No Linux build, multi-hour soak, audible mix check, low-end device testing or exhaustive manual playthrough was performed. Check remapped controls, riding across chunk boundaries, live map updates, audio transitions and save/reopen during extended play on a disposable world.

## Reproduction and provenance

CMake 4.4.3, Visual Studio 18 2026 x64, MSVC 19.51, C++17, Release. The builds used the clean local GLFW 3.4, GLAD v0.1.36, GLM 1.0.1 and miniaudio 0.11.25 checkouts. GLAD used its packaged XML with Python 3.12 and UTF-8 mode. The project pins are unchanged. Separate full and demo builds and both drivers also compiled with `-DCMAKE_COMPILE_WARNING_AS_ERROR=ON` (see `strict-*.log`). The local scripts, exact build arguments and logs are in the evidence folder. Use a fresh output directory for each new run.

```powershell
$d = (Resolve-Path build/audit-20261220).Path
$env:PYTHONUTF8 = '1'
$env:PYTHONPATH = (Resolve-Path build/gen25-20261122/map-deps).Path
& "$d/build.ps1" full candidate
& "$d/build.ps1" demo candidate
py -3.14 tools/validate_visual_polish.py --phase release --full "$d/full/Release/VoxelFrontier.exe" --demo "$d/demo/Release/VoxelFrontier.exe" --output "$d/release"
py -3.14 tools/validate_visual_polish.py --phase functional --driver "$d/full-driver/Release/StabilityDriver.exe" --output "$d/functional-final"
py -3.14 "$d/check.py" extra checkpoint-generator
py -3.14 -B "$d/terrain.py"
py -3.14 tools/generate_item_thumbnails.py --check
```

The audit used isolated marked working directories and temporary directories, with master volume zero. The source fingerprint is SHA-256 of the local `source.sha256` list of 185 inputs, including the CMake project, source, headers, stability code, preview manifest and functional runner. The following hashes identify the tested builds.

| Input or binary | SHA-256 |
| --- | --- |
| Source list | `a9153c93c256c965f6b43cd02799646f68b544ec02e29eddf9a11b4b410a06f0` |
| Original full | `85a26282645087a32c24e1d3d7a3a2a69d0538ba38295d205401db0b1e486ddf` |
| Updated full | `b174217864c2919bc9dace023749f5871adcaac3715a49ecfa2294efe93d10c4` |
| Updated demo | `972142c7a574b7b9f86751bdcd39db54ee8ed0960e3379d166d30084cf9f400c` |
| Full driver | `3a846dd6a5626077e34f83db83aa4c15b36c7147ab1f2d3c1e693045198bafe1` |
| Demo driver | `37545db69c8f6f65510c405b8b7c7e123b6a5efb8f5fd074f4a5aef81976aa3d` |

## Windows release files

Inno Setup 7.1.0 packaged the tested full executable as `VoxelFrontier-v2.20.3-Windows-Setup.exe` (71,655,370 bytes, SHA-256 `5373783a175515ab8e18d41150290b7e32553981005742e5e451a30a264cb1d2`). The standalone download is the tested demo executable unchanged (77,520,384 bytes). All 135 embedded resources in each executable matched the source files byte for byte. The installer was built without installing the game.
