#!/usr/bin/env python3
"""Графики зависимости времени токенизации от объёма входных данных (вход: scaling.tsv)."""
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: plot_scaling.py scaling.tsv out.png")
    rows = [l.rstrip("\n").split("\t") for l in open(sys.argv[1], encoding="utf-8") if l.strip()]
    head, data = rows[0], np.array([[float(x) for x in r] for r in rows[1:]])
    col = {name: i for i, name in enumerate(head)}
    kb = data[:, col["text_kb"]]
    tok = data[:, col["tokenize_sec"]]
    full = data[:, col["full_sec"]]
    fig, ax = plt.subplots(1, 2, figsize=(12, 5))
    ax[0].plot(kb, tok, "o-", label="токенизация")
    ax[0].plot(kb, full, "s-", label="токенизация + стемминг + частоты")
    if len(kb) >= 2:
        k = np.polyfit(kb, tok, 1)
        ax[0].plot(kb, np.polyval(k, kb), "--", color="gray", label=f"линейная аппроксимация: {k[0]*1e6:.2f} мкс/КБ")
    ax[0].set_xlabel("Объём текста, КБ")
    ax[0].set_ylabel("Время, с")
    ax[0].set_title("Время от объёма входных данных")
    ax[0].grid(alpha=0.3)
    ax[0].legend()
    ax[1].plot(kb, kb / np.maximum(tok, 1e-9), "o-", label="токенизация")
    ax[1].plot(kb, kb / np.maximum(full, 1e-9), "s-", label="полный проход")
    ax[1].set_xlabel("Объём текста, КБ")
    ax[1].set_ylabel("Скорость, КБ/с")
    ax[1].set_title("Скорость обработки")
    ax[1].grid(alpha=0.3)
    ax[1].legend()
    plt.tight_layout()
    plt.savefig(sys.argv[2], dpi=150)


if __name__ == "__main__":
    main()
