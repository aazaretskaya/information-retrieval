#!/usr/bin/env python3
"""Оценка позиционного поиска и baseline AND по P, DCG, NDCG и ERR."""

import argparse
import math
import subprocess
from pathlib import Path


def read_qrels(path: Path):
    rows = []
    for number, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not raw or raw.startswith("#"):
            continue
        parts = raw.split("\t")
        if len(parts) != 2:
            raise ValueError(f"{path}:{number}: ожидаются два поля TSV")
        grades = {}
        for item in parts[1].split(","):
            item = item.strip()
            if not item:
                continue
            doc, grade = item.split(":", 1) if ":" in item else (item, "1")
            grades[int(doc)] = int(grade)
        rows.append((parts[0], grades))
    return rows


def run_query(binary: Path, index: Path, query: str, ignore_positions: bool):
    command = [str(binary), "search", "--index", str(index), "--limit", "0", "--no-stats"]
    if ignore_positions:
        command.append("--ignore-positions")
    completed = subprocess.run(
        command,
        input=query + "\n",
        text=True,
        encoding="utf-8",
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if completed.returncode != 0:
        raise RuntimeError(
            f"Запрос {query!r} завершился с кодом {completed.returncode}: "
            f"{completed.stdout}{completed.stderr}"
        )
    return [int(line.split("\t", 2)[1]) for line in completed.stdout.splitlines()
            if line.startswith("DOC\t")]


def metrics(docs, grades, cutoff):
    returned = set(docs)
    relevant = {doc for doc, grade in grades.items() if grade > 0}
    hits = len(returned & relevant)
    set_precision = hits / len(returned) if returned else (1.0 if not relevant else 0.0)
    set_recall = hits / len(relevant) if relevant else (1.0 if not returned else 0.0)
    set_f1 = (2 * set_precision * set_recall / (set_precision + set_recall)
              if set_precision + set_recall else 0.0)
    exact = float(returned == relevant)

    gains = [grades.get(doc, 0) for doc in docs[:cutoff]]
    precision_at_k = sum(grade > 0 for grade in gains) / cutoff
    dcg = sum((2**grade - 1) / math.log2(rank + 1)
              for rank, grade in enumerate(gains, 1))
    ideal = sorted(grades.values(), reverse=True)[:cutoff]
    idcg = sum((2**grade - 1) / math.log2(rank + 1)
               for rank, grade in enumerate(ideal, 1))
    ndcg = dcg / idcg if idcg else 1.0
    max_grade = max(grades.values(), default=0)
    err = 0.0
    continuation = 1.0
    for rank, grade in enumerate(gains, 1):
        probability = (2**grade - 1) / (2**max_grade) if max_grade else 0.0
        err += continuation * probability / rank
        continuation *= 1.0 - probability
    return [set_precision, set_recall, set_f1, exact, precision_at_k, dcg, ndcg, err]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--index", type=Path, required=True)
    parser.add_argument("--qrels", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--cutoff", type=int, default=5)
    args = parser.parse_args()

    names = ["set_precision", "set_recall", "set_f1", "exact_match",
             f"p@{args.cutoff}", f"dcg@{args.cutoff}", f"ndcg@{args.cutoff}", f"err@{args.cutoff}"]
    output = ["model\tquery\treturned\trelevant\t" + "\t".join(names)]
    summaries = {}
    rows = read_qrels(args.qrels)
    for model, ignore_positions in (("and_baseline", True), ("positional", False)):
        sums = [0.0] * len(names)
        for query, grades in rows:
            docs = run_query(args.binary.resolve(), args.index.resolve(), query, ignore_positions)
            values = metrics(docs, grades, args.cutoff)
            sums = [left + right for left, right in zip(sums, values)]
            output.append("\t".join([
                model, query, str(len(docs)), str(sum(value > 0 for value in grades.values())),
                *(f"{value:.6f}" for value in values),
            ]))
        summaries[model] = [value / len(rows) for value in sums] if rows else sums

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text("\n".join(output) + "\n", encoding="utf-8")
    print("queries\t" + str(len(rows)))
    print("model\t" + "\t".join(names))
    for model in ("and_baseline", "positional"):
        print(model + "\t" + "\t".join(f"{value:.6f}" for value in summaries[model]))
    improvement = [right - left for left, right in zip(summaries["and_baseline"], summaries["positional"])]
    print("delta\t" + "\t".join(f"{value:+.6f}" for value in improvement))


if __name__ == "__main__":
    main()
