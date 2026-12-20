# v2.20.3 — Coastlines, Combat & Stability

Released December 20, 2026 for Windows x64.

Download [**Windows Setup**](https://github.com/BocchiTheTank131/Codex-Minecraft/releases/download/v2.20.3/VoxelFrontier-v2.20.3-Windows-Setup.exe) for the full game with persistent worlds, or [**Windows Standalone**](https://github.com/BocchiTheTank131/Codex-Minecraft/releases/download/v2.20.3/VoxelFrontier-v2.20.3-Windows-Standalone.exe) for the stateless demo. The demo does not save progress. Use [SHA256SUMS.txt](https://github.com/BocchiTheTank131/Codex-Minecraft/releases/download/v2.20.3/SHA256SUMS.txt) to verify either download.

## What's new

- **New coastlines.** Generator V25 brings smaller continents and ocean basins, more varied beaches and rocky headlands, and shorter ocean crossings. Create a new world to explore the changes. Existing worlds keep their original generator, including in unexplored chunks.
- **Pillager combat.** Watch for the windup, then move out of reach, face the strike with a raised shield, or interrupt it with an axe. Pillagers check cover at impact, can take short detours around obstacles and return to their posts after losing sight of you.
- **Melee targeting.** Hits use the nearest visible surface of the target. The four original billboard enemies retain their art and attack behavior.
- **Streaming and rendering.** Obsolete mesh results are discarded when chunks unload. A failed terrain packing operation preserves the previous mesh. Worker shutdown and graphics resource cleanup are more reliable.
- **Safer saves.** A manual save during a queued autosave now keeps a distinct previous checkpoint. The game handles interrupted world metadata updates more reliably and rejects incomplete writes and malformed recovery records.
- **Maps and settings.** Map surveys skip rows beyond the reveal radius and clear stale refresh work on reload. Malformed settings are less likely to overwrite valid preferences.

## Compatibility and testing

Both Windows builds passed the release checks, with 11 full-game and 9 demo smoke tests. All 17 functional suites passed. Each build matched 663 historical V1–V22 records, 495 exact V23 fixtures and 738 exact V24 fixtures. All 365 inventory previews and their mappings are unchanged.

See the [V25 maps and spawn comparisons](https://github.com/BocchiTheTank131/Codex-Minecraft/blob/v2.20.3/docs/GENERATOR_V25_VALIDATION.md), [combat and streaming tests](https://github.com/BocchiTheTank131/Codex-Minecraft/blob/v2.20.3/docs/COMBAT_STREAMING_VALIDATION.md) and [maintenance audit](https://github.com/BocchiTheTank131/Codex-Minecraft/blob/v2.20.3/docs/MAINTENANCE_AUDIT_2026-12-20.md) for measurements and limitations.

The geography comparisons cover three seeds. Map scan timings measure one operation and do not predict overall frame rates. Linux, low-end GPUs, audible playback and multi-hour sessions remain unverified for this release.
