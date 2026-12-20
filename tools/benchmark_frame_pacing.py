"""Compare two native village benchmark drivers with the same fixed simulation.

Build both drivers with the same tests/village_benchmark.inc and with their own
matching production binaries. Run without concurrent builds or GL benchmarks.
"""
import argparse
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import statistics
import subprocess


DEFAULT_CASES = [(0, 8, 30), (1, 8, 30), (1, 16, 30), (1, 32, 30),
                 (0, 64, 30), (1, 8, 4), (1, 8, 60)]
TIMINGS = ("work_ms", "wall_ms", "simulation_ms", "npc_ai_last_tick_ms",
           "gpu_ms", "input_ms", "render_ms", "pre_swap_ms", "presentation_ms")


def parse_case(text):
    try:
        quality, distance, villagers = map(int, text.split(":"))
    except ValueError as error:
        raise argparse.ArgumentTypeError("Expected QUALITY:DISTANCE:VILLAGERS") from error
    if quality not in (0, 1, 2) or not 2 <= distance <= 64 or not 1 <= villagers <= 128:
        raise argparse.ArgumentTypeError("Use quality 0–2, distance 2–64 and villagers 1–128")
    return quality, distance, villagers


def distributions(values):
    ordered = sorted(values)
    if not ordered:
        return None
    return {
        "samples": len(ordered),
        "mean": statistics.mean(ordered),
        "median": statistics.median(ordered),
        "p95": ordered[math.ceil(len(ordered) * .95) - 1],
        "p99": ordered[math.ceil(len(ordered) * .99) - 1],
        "max": ordered[-1],
    }


def summarize(path, expected_frames):
    with path.open(newline="", encoding="utf-8") as source:
        frames = [{key: float(value) for key, value in row.items()} for row in csv.DictReader(source)]
    if len(frames) != expected_frames:
        raise RuntimeError(f"Expected {expected_frames} samples, received {len(frames)} in {path}")
    for frame in frames:
        frame["presentation_ms"] = max(0, frame["work_ms"] - frame["pre_swap_ms"])
    columns = (*TIMINGS, "ram_mb", "loaded", "triangles", "visible_entity_parts")
    return {key: distributions(frame[key] for frame in frames if frame[key] >= 0) for key in columns}


def measure(name, exe, case, duration, root):
    quality, distance, villagers = case
    run = root / name
    profile = run / "profile"
    temporary = run / "tmp"
    profile.mkdir(parents=True)
    temporary.mkdir()
    (profile / ".voxel_test_sandbox").touch()
    (profile / "voxel_settings.cfg").write_text("music_volume=0\nvsync=0\n", encoding="utf-8")
    env = dict(os.environ, VOXEL_FRONTIER_DATA_DIR=str(profile), TMP=str(temporary), TEMP=str(temporary))
    command = [exe, "--village-benchmark", run, str(villagers), str(distance), "60",
               str(duration), str(quality)]
    print(name, flush=True)
    with (run / "run.log").open("w", encoding="utf-8") as log:
        subprocess.run(command, cwd=profile, env=env, stdout=log, stderr=subprocess.STDOUT,
                       timeout=180 + duration, check=True)
    return summarize(run / "frames.csv", duration * 60)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--candidate", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--duration", type=int, default=12, help="Measured seconds at fixed 60 Hz")
    parser.add_argument("--repeats", type=int, default=2)
    parser.add_argument("--case", type=parse_case, action="append", help="QUALITY:DISTANCE:VILLAGERS")
    args = parser.parse_args()
    if args.duration < 1 or args.repeats < 1:
        parser.error("Duration and repeats must be positive")
    binaries = {"baseline": args.baseline.resolve(strict=True), "candidate": args.candidate.resolve(strict=True)}
    output = args.output.resolve()
    output.mkdir(parents=True)
    summary = {
        "seed": 20260917,
        "simulation_hz": 60,
        "duration_seconds": args.duration,
        "binaries": {name: {"path": str(exe), "sha256": hashlib.sha256(exe.read_bytes()).hexdigest()}
                     for name, exe in binaries.items()},
        "runs": {},
    }
    for repeat in range(args.repeats):
        order = tuple(binaries) if repeat % 2 == 0 else tuple(reversed(binaries))
        for case in args.case or DEFAULT_CASES:
            quality, distance, villagers = case
            for variant in order:
                name = f"{variant}-r{repeat}-q{quality}-rd{distance}-n{villagers}"
                summary["runs"][name] = measure(name, binaries[variant], case, args.duration, output)
                (output / "measurements.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
