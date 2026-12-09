#!/usr/bin/env python3
"""Строит сравнение размера и скорости чтения для несжатого индекса, VB и gamma."""
import argparse
from pathlib import Path
import matplotlib.pyplot as plt


def key_values(path: Path):
    values = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        parts = line.split("\t")
        if len(parts) == 2:
            values[parts[0]] = parts[1]
        elif parts and parts[0] == "core_total" and len(parts) >= 3:
            values["original_core"] = parts[1]
            values["compressed_core"] = parts[2]
    return values


def decode_rows(path: Path):
    rows = {}
    lines = path.read_text(encoding="utf-8").splitlines()[1:]
    for line in lines:
        mode, _, _, _, speed = line.split("\t")
        rows[mode] = float(speed)
    return rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()

    prefix = "full_" if (args.results / "full_stats_vb.txt").exists() else ""
    stats_vb = key_values(args.results / f"{prefix}stats_vb.txt")
    stats_gamma = key_values(args.results / f"{prefix}stats_gamma.txt")
    decode_vb = decode_rows(args.results / f"{prefix}decode_vb.tsv")
    decode_gamma = decode_rows(args.results / f"{prefix}decode_gamma.tsv")

    original_mib = int(stats_vb["original_core"]) / 2**20
    sizes = [original_mib, int(stats_vb["compressed_core"]) / 2**20,
             int(stats_gamma["compressed_core"]) / 2**20]
    original_speed = (decode_vb.get("uncompressed", 0) + decode_gamma.get("uncompressed", 0)) / 2
    speeds = [original_speed, decode_vb.get("vb", 0), decode_gamma.get("gamma", 0)]
    labels = ["Без сжатия", "Variable Byte", "Gamma"]
    colors = ["#8c96a0", "#2f80ed", "#9b51e0"]

    fig, axes = plt.subplots(1, 2, figsize=(11, 4.6))
    axes[0].bar(labels, sizes, color=colors)
    axes[0].set_ylabel("Размер словаря + постингов, МиБ")
    axes[0].set_title("Размер ядра индекса")
    axes[0].grid(axis="y", alpha=.25)
    for i, value in enumerate(sizes): axes[0].text(i, value, f"{value:.2f}", ha="center", va="bottom")

    axes[1].bar(labels, speeds, color=colors)
    axes[1].set_ylabel("Млн постингов/с")
    axes[1].set_title("Чтение и декодирование")
    axes[1].grid(axis="y", alpha=.25)
    for i, value in enumerate(speeds): axes[1].text(i, value, f"{value:.1f}", ha="center", va="bottom")

    fig.suptitle("Сравнение способов хранения инвертированного индекса")
    fig.tight_layout()
    args.out.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(args.out, dpi=180, bbox_inches="tight")


if __name__ == "__main__":
    main()

