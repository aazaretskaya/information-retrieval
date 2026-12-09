#!/usr/bin/env python3
"""Проверка результатов CLI по qrels и расчёт метрик качества."""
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


def run_query(binary: Path, index: Path, query: str, synonyms: Path, expand: bool):
    completed = subprocess.run(
        [str(binary), "search", "--index", str(index), "--synonyms", str(synonyms),
         "--expand", "1" if expand else "0", "--limit", "0", "--no-stats"],
        input=query + "\n",
        text=True,
        encoding="utf-8",
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if completed.returncode != 0:
        raise RuntimeError(f"Запрос {query!r} завершился с кодом {completed.returncode}: {completed.stdout}{completed.stderr}")
    docs = []
    for line in completed.stdout.splitlines():
        if line.startswith("DOC\t"):
            docs.append(int(line.split("\t", 2)[1]))
    return docs


def ranked_metrics(docs, grades, cutoff):
    gains = [grades.get(doc, 0) for doc in docs[:cutoff]]
    hits = sum(grade > 0 for grade in gains)
    precision_at_k = hits / cutoff
    dcg = sum((2**grade - 1) / math.log2(rank + 1) for rank, grade in enumerate(gains, 1))
    ideal = sorted(grades.values(), reverse=True)[:cutoff]
    idcg = sum((2**grade - 1) / math.log2(rank + 1) for rank, grade in enumerate(ideal, 1))
    ndcg = dcg / idcg if idcg else 1.0
    max_grade = max(grades.values(), default=0)
    err = 0.0
    continuation = 1.0
    for rank, grade in enumerate(gains, 1):
        probability = (2**grade - 1) / (2**max_grade) if max_grade else 0.0
        err += continuation * probability / rank
        continuation *= 1.0 - probability
    return precision_at_k, dcg, ndcg, err


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--index", type=Path, required=True)
    parser.add_argument("--qrels", type=Path, required=True)
    parser.add_argument("--synonyms", type=Path, required=True)
    parser.add_argument("--expand", type=int, choices=(0, 1), required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--cutoff", type=int, default=5)
    args = parser.parse_args()

    columns = ["query", "returned", "relevant", "set_precision", "set_recall", "set_f1", "exact",
               f"p@{args.cutoff}", f"dcg@{args.cutoff}", f"ndcg@{args.cutoff}", f"err@{args.cutoff}"]
    output = ["\t".join(columns)]
    sums = [0.0] * 8
    rows = read_qrels(args.qrels)
    for query, grades in rows:
        docs = run_query(args.binary.resolve(), args.index.resolve(), query,
                         args.synonyms.resolve(), bool(args.expand))
        returned = set(docs)
        relevant = {doc for doc, grade in grades.items() if grade > 0}
        hits = len(returned & relevant)
        precision = hits / len(returned) if returned else (1.0 if not relevant else 0.0)
        recall = hits / len(relevant) if relevant else (1.0 if not returned else 0.0)
        f1 = 2 * precision * recall / (precision + recall) if precision + recall else 0.0
        exact = float(returned == relevant)
        p_at_k, dcg, ndcg, err = ranked_metrics(docs, grades, args.cutoff)
        values = [precision, recall, f1, exact, p_at_k, dcg, ndcg, err]
        sums = [a + b for a, b in zip(sums, values)]
        output.append("\t".join([
            query, str(len(docs)), str(len(relevant)),
            *(f"{value:.6f}" for value in values),
        ]))

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text("\n".join(output) + "\n", encoding="utf-8")
    means = [value / len(rows) for value in sums] if rows else sums
    names = ["set_precision", "set_recall", "set_f1", "exact_match", f"p@{args.cutoff}",
             f"dcg@{args.cutoff}", f"ndcg@{args.cutoff}", f"err@{args.cutoff}"]
    print(f"mode\t{'synonyms' if args.expand else 'baseline'}")
    print(f"queries\t{len(rows)}")
    for name, value in zip(names, means):
        print(f"macro_{name}\t{value:.6f}")


if __name__ == "__main__":
    main()
