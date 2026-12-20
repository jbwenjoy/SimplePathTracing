"""Summarize complete runs only. Values are milliseconds per full spp or post pass."""
import csv
from collections import defaultdict
from pathlib import Path
from statistics import median
import sys

folder = Path(sys.argv[1])
times = defaultdict(dict)
with (folder / "raw.csv").open(newline="") as stream:
    for row in csv.DictReader(stream):
        group = times[row["variant"]]
        index = int(row["round"])
        if index in group:
            raise ValueError("Duplicate result")
        group[index] = (float(row["gpu_ms_per_iteration"]), float(row["wall_ms_per_iteration"]))

names = [s.split()[0] for s in (folder / "cases.txt").read_text().splitlines()]
names += ["post_plain", "post_filter"]
if set(names) != set(times) or any(set(group) != set(range(1, 10)) for group in times.values()):
    raise ValueError("Incomplete run")

gpu = {}
with (folder / "summary.csv").open("w", newline="") as stream:
    writer = csv.writer(stream, lineterminator="\n")
    writer.writerow(["variant", "gpu_ms_p25", "gpu_ms_median", "gpu_ms_p75", "wall_ms_median"])
    for name in names:
        g, wall = zip(*times[name].values())
        g = sorted(g)
        gpu[name] = g[4]
        writer.writerow([name, g[2], g[4], g[6], median(wall)])
        print(f"{name:18} {g[4]:9.5f} ms GPU   [{g[2]:.5f}, {g[6]:.5f}]  wall {median(wall):.5f}")

for a, b in [("tile_1x1", "tile_8x8"), ("full_1x1", "full_8x8"),
             ("new_1x1", "new_8x8"), ("baseline", "new_8x8")]:
    ratios = [times[a][i][0] / times[b][i][0] for i in times[a]]
    print(f"{a} -> {b}: {gpu[a]/gpu[b]:.2f}x  paired range {min(ratios):.2f}..{max(ratios):.2f}")
