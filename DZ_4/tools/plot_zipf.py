#!/usr/bin/env python3
"""График распределения терминов по частотностям (логарифмическая шкала) и закон Ципфа.

Вход: файл рангов от `lab3 stats --zipf PREFIX` (строки "ранг<TAB>частота<TAB>терм").

Закон Ципфа (лекция):  f * r = k,  то есть  f = k / r
  f — частота слова, r — его ранг в списке, отсортированном по убыванию частоты.
  Константа k подбирается по МНК в логарифмической шкале: log k = среднее(log f + log r)
  по логарифмически равномерной выборке рангов (чтобы хвост из миллионов редких слов
  не заглушал остальную часть распределения).

Поправка Мандельброта (необязательно, флаг --mandelbrot):  f = P * (r + rho)^(-B),
  log f = log P - B * log(r + rho); P, rho, B подбираются перебором rho и B с МНК для log P.
"""
import argparse
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


def load(path):
    ranks, freqs = [], []
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            parts = line.rstrip("\n").split("\t", 2)
            if len(parts) < 2:
                continue
            ranks.append(int(parts[0]))
            freqs.append(int(parts[1]))
    return np.array(ranks, dtype=np.float64), np.array(freqs, dtype=np.float64)


def log_sample(n, points=3000):
    idx = np.unique(np.round(np.logspace(0, np.log10(n), points)).astype(np.int64)) - 1
    return idx[(idx >= 0) & (idx < n)]


def fit_zipf(r, f):
    s = log_sample(len(r))
    return np.exp(np.mean(np.log(f[s]) + np.log(r[s])))


def fit_mandelbrot(r, f):
    s = log_sample(len(r))
    rs, lf = r[s], np.log(f[s])
    best = (None, None, None, np.inf)
    for rho in np.concatenate([[0.0], np.logspace(-1, 3.5, 70)]):
        lr = np.log(rs + rho)
        for b in np.linspace(0.4, 2.0, 161):
            logp = np.mean(lf + b * lr)
            err = np.mean((lf - (logp - b * lr)) ** 2)
            if err < best[3]:
                best = (np.exp(logp), rho, b, err)
    return best[:3]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("ranks", help="файл рангов (…_raw.tsv или …_stem.tsv)")
    ap.add_argument("output", help="PNG-файл графика")
    ap.add_argument("--title", default="Распределение терминов и закон Ципфа")
    ap.add_argument("--mandelbrot", action="store_true", help="добавить поправку Мандельброта")
    args = ap.parse_args()

    r, f = load(args.ranks)
    if len(r) == 0:
        sys.exit("пустой файл рангов")
    k = fit_zipf(r, f)
    step = max(1, len(r) // 200000)  # прореживание только для скорости отрисовки
    sel = np.unique(np.concatenate([np.arange(0, len(r), step), log_sample(len(r))]))

    plt.figure(figsize=(10, 6.5))
    plt.loglog(r[sel], f[sel], ".", markersize=2, label="Корпус")
    plt.loglog(r[sel], k / r[sel], "--", linewidth=1.5, label=f"Закон Ципфа f·r = k, k = {k:,.0f}")
    print(f"zipf_k\t{k:.1f}")
    if args.mandelbrot:
        p, rho, b = fit_mandelbrot(r, f)
        plt.loglog(r[sel], p * (r[sel] + rho) ** (-b), "-", linewidth=1.5,
                   label=f"Мандельброт f = P·(r+ρ)^(-B): P={p:,.0f}, ρ={rho:.1f}, B={b:.2f}")
        print(f"mandelbrot_P\t{p:.1f}\nmandelbrot_rho\t{rho:.3f}\nmandelbrot_B\t{b:.3f}")
    plt.xlabel("Ранг r (log)")
    plt.ylabel("Частота f (log)")
    plt.title(args.title)
    plt.grid(True, which="both", alpha=0.3)
    plt.legend()
    plt.tight_layout()
    plt.savefig(args.output, dpi=150)


if __name__ == "__main__":
    main()
