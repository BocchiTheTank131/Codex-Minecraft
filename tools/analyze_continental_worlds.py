"""Compare paired V24 and V25 native terrain map samples and render labeled maps."""

import argparse
from collections import deque
import csv
from hashlib import sha256
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont


SEEDS = (42, 20260917, 123456789)
EXTENTS = (15360, 46080)
VERSIONS = (24, 25)
MAP_DTYPE = np.dtype([
    ("biome", "u1"), ("flags", "u1"), ("height", "<i2"), ("temperature", "<f4"),
    ("humidity", "<f4"), ("continentalness", "<f4"), ("river", "<f4"),
    ("erosion", "<f4"), ("ravine", "<f4"),
])
# Same biome colors as the preceding density/expansion audit maps.
BIOME_COLORS = np.array([
    (150,181,87),(54,117,62),(221,194,119),(121,127,112),(218,234,235),
    (129,196,103),(198,216,215),(136,146,151),(242,248,255),(91,166,98),
    (238,217,166),(37,90,162),(178,222,244),(164,205,211),(116,172,218),
    (145,195,226),(231,239,216),(56,120,116),(41,89,82),(65,120,167),
    (157,164,161),(32,79,50),(95,157,102),(145,153,114),(25,127,62),
    (87,163,76),(70,113,91),(181,180,76),(160,154,65),(204,174,99),
    (180,94,54),(135,111,60),(156,101,156),(39,158,185),(56,130,183),
], dtype="u1")


def read_csv(path):
    with path.open(newline="", encoding="utf-8-sig") as source:
        return list(csv.DictReader(source))


def write_csv(path, fields, rows):
    with path.open("w", newline="", encoding="utf-8") as output:
        writer = csv.DictWriter(output, fields)
        writer.writeheader()
        writer.writerows(rows)


def component_areas(ocean):
    """Return cell counts per four-neighbor connected land/ocean component."""
    side = ocean.shape[0]
    cells = ocean.tobytes()
    visited = bytearray(len(cells))
    areas = ([], [])
    for start, category in enumerate(cells):
        if visited[start]:
            continue
        visited[start] = 1
        queue = deque([start])
        count = 0
        while queue:
            index = queue.popleft()
            count += 1
            for neighbor in neighbors(index, side):
                if not visited[neighbor] and cells[neighbor] == category:
                    visited[neighbor] = 1
                    queue.append(neighbor)
        areas[category].append(count)
    return areas


def neighbors(index, side):
    z, x = divmod(index, side)
    if z:
        yield index - side
    if z < side - 1:
        yield index + side
    if x:
        yield index - 1
    if x < side - 1:
        yield index + 1


def ocean_distances(ocean, east_edges, south_edges):
    """Count cardinal grid steps from ocean cells to the first in-map coastline."""
    coastal = np.zeros_like(ocean)
    coastal[:, :-1] |= east_edges
    coastal[:, 1:] |= east_edges
    coastal[:-1, :] |= south_edges
    coastal[1:, :] |= south_edges
    starts = np.flatnonzero(coastal & ocean).tolist()
    cells = ocean.tobytes()
    distances = [-1] * len(cells)
    for index in starts:
        distances[index] = 0
    side = ocean.shape[0]
    queue = deque(starts)
    while queue:
        index = queue.popleft()
        for neighbor in neighbors(index, side):
            if cells[neighbor] and distances[neighbor] == -1:
                distances[neighbor] = distances[index] + 1
                queue.append(neighbor)
    return np.array(distances, dtype=np.int16).reshape(ocean.shape)


def axis_ocean_runs(ocean):
    """Measure in-map land-to-land runs and count runs clipped by map edges."""
    enclosed, clipped = [], []
    side = ocean.shape[0]
    for sweep in (ocean, ocean.T):
        for row in sweep:
            padded = np.pad(row, 1)
            boundaries = np.flatnonzero(padded[:-1] != padded[1:])
            for start, end in zip(boundaries[::2], boundaries[1::2]):
                runs = clipped if start == 0 or end == side else enclosed
                runs.append(int(end - start))
    return enclosed, clipped


def percentile(values, p):
    return float(np.percentile(values, p)) if len(values) else None


def measure(data, ocean, spacing, sea_level):
    east_edges = ocean[:, :-1] != ocean[:, 1:]
    south_edges = ocean[:-1, :] != ocean[1:, :]
    coast_length = int(east_edges.sum() + south_edges.sum()) * spacing
    enclosed_runs, clipped_runs = axis_ocean_runs(ocean)
    land_areas, ocean_areas = component_areas(ocean)
    ocean_distance = ocean_distances(ocean, east_edges, south_edges)
    bounded_distance = ocean_distance[ocean_distance >= 0].astype(float)
    height = data["height"]
    extent = spacing * ocean.shape[0]
    result = dict(
        land_percent=float((~ocean).mean() * 100),
        above_sea_percent=float((height > sea_level).mean() * 100),
        coastline_grid_blocks=coast_length,
        coastline_blocks_per_square_kblock=coast_length / (extent / 1000) ** 2,
        distance_to_coast_ocean_p90_blocks=percentile((bounded_distance + .5) * spacing, 90),
        ocean_axis_crossing_p90_blocks=percentile(np.asarray(enclosed_runs) * spacing, 90),
        ocean_axis_crossings=len(enclosed_runs), ocean_axis_clipped_runs=len(clipped_runs),
        ocean_axis_longest_observed_run_blocks=max(enclosed_runs + clipped_runs, default=0) * spacing,
        ocean_cells_with_in_map_coast=int(bounded_distance.size),
        biome_count=int(np.unique(data["biome"]).size),
        land_height_p50=percentile(height[~ocean], 50), land_height_p95=percentile(height[~ocean], 95),
        map_min_y=int(height.min()), map_max_y=int(height.max()),
    )
    for name, areas in (("land", land_areas), ("ocean", ocean_areas)):
        total = sum(areas)
        largest = max(areas, default=0)
        result.update({
            f"{name}_components": len(areas),
            f"{name}_components_at_least_4_samples": sum(area >= 4 for area in areas),
            f"{name}_largest_component_blocks2": largest * spacing ** 2,
            f"{name}_largest_component_share_percent": largest / total * 100 if total else None,
            f"{name}_weighted_component_blocks2": sum(area ** 2 for area in areas) / total * spacing ** 2 if total else None,
        })
    return result, ocean_distance


def plot_tiles(data, ocean, ocean_distance):
    height = data["height"].astype(float)
    dz, dx = np.gradient(height)
    shade = np.clip(1 + dz * .020 - dx * .018, .64, 1.16)
    relief = np.clip(BIOME_COLORS[data["biome"]] * shade[..., None], 0, 255).astype("u1")
    depth = np.minimum(1, np.maximum(0, ocean_distance) / 30.0)
    land_color = np.broadcast_to(np.array([180, 167, 118]), relief.shape)
    shallow, deep = np.array([75, 151, 178]), np.array([26, 62, 105])
    ocean_color = shallow * (1 - depth[..., None]) + deep * depth[..., None]
    topology = np.where(ocean[..., None], ocean_color, land_color).astype("u1")
    return Image.fromarray(relief), Image.fromarray(topology)


def format_distance(value):
    return "n/a" if value is None else f"{value:,.0f} blocks"


def draw_pair(path, seed, extent, maps, spawns):
    side = maps[24][0][0].width
    spacing = extent // side
    title, label, small = (ImageFont.load_default(size=size) for size in (25, 18, 14))
    image = Image.new("RGB", (side * 2 + 76, side * 2 + 212), "#182129")
    text = ImageDraw.Draw(image)
    text.text((24, 14), f"Seed {seed:,} | {extent:,} x {extent:,} blocks", font=title, fill="#f2f5f4")
    text.text((24, 45), f"North is up (-Z) | Map centered on (0, 0) | {side} x {side} samples | {spacing}-block spacing",
              font=small, fill="#b8cbd0")
    for column, version in enumerate(VERSIONS):
        (relief, topology), metrics = maps[version]
        x = 24 + column * (side + 28)
        text.text((x, 73), f"Generator V{version}  /  biome and relief", font=label, fill="white")
        image.paste(relief, (x, 100))
        text.text((x, side + 114), f"Land {metrics['land_percent']:.1f}% | Coastal grid {metrics['coastline_grid_blocks']:,} blocks",
                  font=small, fill="#deebef")
        text.text((x, side + 135), f"Ocean distance-to-coast P90 {format_distance(metrics['distance_to_coast_ocean_p90_blocks'])}",
                  font=small, fill="#deebef")
        image.paste(topology, (x, side + 160))
        spawn = spawns.get((seed, version))
        if spawn:
            px = round((float(spawn["x"]) + extent / 2) / spacing)
            pz = round((float(spawn["z"]) + extent / 2) / spacing)
            if 0 <= px < side and 0 <= pz < side:
                for y in (100, side + 160):
                    text.ellipse((x + px - 5, y + pz - 5, x + px + 5, y + pz + 5), fill="#ffca5f", outline="#27221a", width=2)
    text.text((24, side * 2 + 174), "Tan is land. Darker blue is farther from the sampled coast. Yellow marks Survival spawn.",
              font=small, fill="#b8cbd0")
    text.text((24, side * 2 + 193), "Topology uses ocean biome IDs and four-way adjacency. The map boundary clips regions.",
              font=small, fill="#b8cbd0")
    image.save(path)


def coast_capture_sites(seed, extent, old_data, data, ocean):
    """Pick a V25 ocean-to-land view, then use the same native camera in V24."""
    side = ocean.shape[0]
    spacing = extent // side
    edges = []
    for dz, dx in ((0, 1), (1, 0)):
        first = ocean[:side - dz, :side - dx]
        second = ocean[dz:, dx:]
        for z, x in np.argwhere(first != second):
            z, x = int(z), int(x)
            water_z, water_x = (z, x) if ocean[z, x] else (z + dz, x + dx)
            land_z, land_x = (z + dz, x + dx) if ocean[z, x] else (z, x)
            if 58 <= data["height"][land_z, land_x] <= 100:
                distance = (z - side // 2) ** 2 + (x - side // 2) ** 2
                edges.append((distance, water_z, water_x, land_z, land_x))
    if not edges:
        return []
    _, water_z, water_x, land_z, land_x = min(edges)
    dx, dz = land_x - water_x, land_z - water_z
    yaw = {(1, 0): 0, (-1, 0): 180, (0, 1): 90, (0, -1): -90}[(dx, dz)]
    x = -extent // 2 + water_x * spacing - dx * spacing * 2
    z = -extent // 2 + water_z * spacing - dz * spacing * 2
    y = max(64, *(int(grid["height"][p]) for grid in (old_data, data)
                  for p in ((water_z, water_x), (land_z, land_x)))) + 65
    return [dict(name=f"seed-{seed}-coast-v{version}", seed=seed, version=version, x=x, y=y, z=z,
                 yaw=yaw, pitch=-29, brightness=50, rd=16, fullbright=0) for version in VERSIONS]


def analyze(args):
    source = args.directory.resolve()
    output = (args.output or source).resolve()
    output.mkdir(parents=True, exist_ok=True)
    map_rows = read_csv(source / "map-samples.csv")
    metadata = {(int(row["seed"]), int(row["version"]), int(row["extent"])): row for row in map_rows}
    expected = {(seed, version, extent) for seed in SEEDS for extent in EXTENTS for version in VERSIONS}
    if metadata.keys() != expected or len(map_rows) != len(expected):
        raise ValueError("Expected one map per seed, extent and generator combination")
    biome_rows = read_csv(source / "map-biomes.csv")
    if [int(row["id"]) for row in biome_rows] != list(range(len(BIOME_COLORS))):
        raise ValueError("Biome metadata does not match the audit palette")
    ocean_ids = [int(row["id"]) for row in biome_rows if row["ocean"] == "1"]
    spawns_path = args.spawns or source / "spawns.csv"
    spawns = {(int(row["seed"]), int(row["version"])): row for row in read_csv(spawns_path)} if spawns_path.exists() else {}
    metrics, camera_sites = [], []
    for seed in SEEDS:
        for extent in EXTENTS:
            maps, grids = {}, {}
            for version in VERSIONS:
                row = metadata[seed, version, extent]
                side = int(row["side"])
                if side != 512 or extent % side:
                    raise ValueError(f"Unexpected sampling grid for {seed=} {version=} {extent=}")
                file = source / f"map-{seed}-v{version}-{extent}.bin"
                raw = file.read_bytes()
                if len(raw) != side ** 2 * MAP_DTYPE.itemsize:
                    raise ValueError(f"Unexpected map payload size for {file}")
                data = np.frombuffer(raw, dtype=MAP_DTYPE).reshape(side, side)
                if data["biome"].max() >= len(BIOME_COLORS) or any(
                    not np.isfinite(data[field]).all() for field in MAP_DTYPE.names[3:]
                ):
                    raise ValueError(f"Invalid sample in {file}")
                ocean = np.isin(data["biome"], ocean_ids)
                numbers, distance = measure(data, ocean, extent // side, int(row["sea_level"]))
                summary = dict(seed=seed, version=version, extent_blocks=extent, samples_per_axis=side,
                               spacing_blocks=extent // side, source_sha256=sha256(raw).hexdigest(),
                               sample_ms=float(row["sampling_ms"]), **numbers)
                metrics.append(summary)
                maps[version] = plot_tiles(data, ocean, distance), summary
                grids[version] = data
            draw_pair(output / f"seed-{seed}-{extent}-comparison.png", seed, extent, maps, spawns)
            if extent == EXTENTS[0]:
                camera_sites += coast_capture_sites(seed, extent, grids[24], grids[25], ocean)
            print(f"Seed {seed}, extent {extent}: {maps[24][1]['land_percent']:.1f}% → {maps[25][1]['land_percent']:.1f}% land", flush=True)
    write_csv(output / "map-metrics.csv", metrics[0].keys(), metrics)
    write_csv(output / "coast-capture-sites.csv",
              ("name", "seed", "version", "x", "y", "z", "yaw", "pitch", "brightness", "rd", "fullbright"), camera_sites)
    (output / "map-metrics.json").write_text(json.dumps({
        "method": {
            "coordinates": "Samples are ordered north to south and west to east centered on the world origin.",
            "classification": "Ocean uses the four ocean biome IDs. Lakes and rivers are part of the remaining land domain.",
            "components": "Four-edge connectivity. Areas are clipped to the sampled window. Each sample represents one spacing-square cell.",
            "coastline": "Internal edges where ocean classification changes, multiplied by sample spacing. Resolution-dependent proxy.",
            "distance_to_coast": "Cardinal grid distance from ocean samples to the nearest in-map land/ocean edge. Ocean with no detected coast is excluded.",
            "ocean_crossings": "Axis-aligned contiguous ocean runs bounded at both ends by land. Runs touching the map boundary are counted separately.",
            "above_sea": "Sampled column terrain height above the generator's sea datum. It is a separate elevation proxy.",
        },
        "maps": metrics,
    }, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="Directory from --generation-continents-maps")
    parser.add_argument("--spawns", type=Path, help="Optional spawns.csv from --generation-continents-checks")
    parser.add_argument("--output", type=Path, help="Write reports elsewhere")
    analyze(parser.parse_args())


if __name__ == "__main__":
    main()
