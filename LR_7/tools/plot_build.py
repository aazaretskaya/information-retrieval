#!/usr/bin/env python3
"""Графики: время построения индекса и размер индекса в зависимости от числа документов (SPIMI и BSBI)."""
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: plot_build.py build_scaling.tsv out.png")
    rows = [l.rstrip("\n").split("\t") for l in open(sys.argv[1], encoding="utf-8") if l.strip()]
    head = rows[0]
    col = {name: i for i, name in enumerate(head)}
    data = {}
    for r in rows[1:]:
        data.setdefault(r[col["algo"]], []).append(
            (int(r[col["docs"]]), float(r[col["build_sec"]]), float(r[col["merge_sec"]]), int(r[col["index_bytes"]])))
    fig, ax = plt.subplots(1, 3, figsize=(16, 4.8))
    for algo, pts in data.items():
        pts.sort()
        d = [p[0] for p in pts]
        ax[0].plot(d, [p[1] for p in pts], "o-", label=algo.upper())
        ax[1].plot(d, [p[2] for p in pts], "o-", label=algo.upper())
        ax[2].plot(d, [p[3] / 1e6 for p in pts], "o-", label=algo.upper())
    for a, title, yl in zip(ax, ["Полное время построения", "Время слияния блоков", "Размер индекса"],
                            ["секунды", "секунды", "МБ"]):
        a.set_title(title)
        a.set_xlabel("Число документов")
        a.set_ylabel(yl)
        a.grid(alpha=0.3)
        a.legend()
    plt.tight_layout()
    plt.savefig(sys.argv[2], dpi=150)


if __name__ == "__main__":
    main()
