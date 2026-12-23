"""Plots our toy-game training curves against OpenSpiel's.

Analysis only. Needs matplotlib.

  build/toy_convergence --config plain > plain.csv
  build/toy_convergence --config paper > paper.csv
  python scripts/plot_toy_convergence.py reference/openspiel_mccfr.csv plain.csv paper.csv out.png
"""

import collections
import csv
import math
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

TITLES = {"kuhn2": "Kuhn poker, 2 players", "kuhn3": "Kuhn poker, 3 players",
          "leduc2": "Leduc poker, 2 players", "leduc3": "Leduc poker, 3 players"}
SERIES = {"openspiel": ("OpenSpiel reference", "#888888", "o"),
          "plain": ("Ours, plain", "#1f77b4", "s"),
          "paper": ("Ours, paper schedule", "#d62728", "^")}

*inputs, output = sys.argv[1:]
data = collections.defaultdict(list)
for path in inputs:
    with open(path) as handle:
        for row in csv.DictReader(handle):
            data[row["game"], row["config"], int(row["iteration"])].append(float(row["exploitability"]))

figure, axes = plt.subplots(2, 2, figsize=(11, 8))
for axis, (game, title) in zip(axes.flat, TITLES.items()):
    for config, (name, color, marker) in SERIES.items():
        points = sorted((i, v) for (g, c, i), v in data.items() if g == game and c == config)
        if not points:
            continue
        mean = [math.exp(sum(map(math.log, v)) / len(v)) for _, v in points]
        axis.plot([i for i, _ in points], mean, color=color, marker=marker, markersize=4, label=name)
    axis.set_xscale("log")
    axis.set_yscale("log")
    axis.set_title(title)
    axis.set_xlabel("iterations")
    axis.set_ylabel("exploitability (antes)")
    axis.grid(True, which="both", alpha=0.25)
    axis.legend()
figure.suptitle("Distance from equilibrium during training (geometric mean of 5 seeds)")
figure.tight_layout()
figure.savefig(output, dpi=130)
