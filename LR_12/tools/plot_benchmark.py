#!/usr/bin/env python3
"""Строит простой график сравнения linear и skip по TSV benchmark."""
import argparse
import csv
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    rows = list(csv.DictReader(args.input.open(encoding="utf-8"), delimiter="\t"))
    queries = list(dict.fromkeys(row["query"] for row in rows))
    values = {(row["query"], row["mode"]): row for row in rows}
    x = list(range(len(queries)))
    width = 0.36

    figure, axes = plt.subplots(1, 2, figsize=(12, 4.5))
    for offset, mode, color in [(-width / 2, "linear", "#7a8b99"), (width / 2, "skip", "#1976b9")]:
        axes[0].bar([value + offset for value in x],
                    [float(values[(query, mode)]["avg_ms"]) for query in queries],
                    width, label=mode, color=color)
        axes[1].bar([value + offset for value in x],
                    [int(values[(query, mode)]["linear_steps"]) for query in queries],
                    width, label=mode, color=color)

    short = [query.replace("common", "common\n").replace(" AND ", " AND\n") for query in queries]
    axes[0].set_title("Среднее время запроса")
    axes[0].set_ylabel("мс")
    axes[1].set_title("Последовательные переходы")
    axes[1].set_ylabel("число переходов")
    for axis in axes:
        axis.set_xticks(x, short)
        axis.grid(axis="y", alpha=0.25)
        axis.legend()
    figure.suptitle("Сравнение линейного пересечения и прыжков по индексу")
    figure.tight_layout()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    figure.savefig(args.output, dpi=170)


if __name__ == "__main__":
    main()
