#!/usr/bin/env python3
"""Evaluate TF-IDF ranking and an unranked docID-order baseline."""
import argparse
import math
import subprocess
from pathlib import Path


def load_queries(path):
    rows = []
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        query_id, query = line.split("\t", 1)
        rows.append((query_id, query))
    return rows


def load_qrels(path):
    qrels = {}
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        query_id, document, grade = line.split("\t")
        qrels.setdefault(query_id, {})[int(document)] = int(grade)
    return qrels


def search(binary, index, query, depth):
    completed = subprocess.run(
        [binary, "search", "--index", index, "--k", str(depth)],
        input=query + "\n", text=True, capture_output=True, check=True,
    )
    documents = []
    for line in completed.stdout.splitlines():
        if line.startswith("DOC\t"):
            fields = line.split("\t", 4)
            documents.append(int(fields[2]))
    return documents


def metrics(ranking, relevance, k):
    ranking = ranking[:k]
    precision = sum(1 for doc in ranking if relevance.get(doc, 0) > 0) / k
    gains = [relevance.get(doc, 0) for doc in ranking]
    dcg = sum((2**grade - 1) / math.log2(rank + 2) for rank, grade in enumerate(gains))
    ideal = sorted(relevance.values(), reverse=True)[:k]
    idcg = sum((2**grade - 1) / math.log2(rank + 2) for rank, grade in enumerate(ideal))
    ndcg = dcg / idcg if idcg else 0.0
    maximum_grade = max(relevance.values(), default=0)
    err, continuation = 0.0, 1.0
    for rank, grade in enumerate(gains, 1):
        probability = (2**grade - 1) / (2**maximum_grade) if maximum_grade else 0.0
        err += continuation * probability / rank
        continuation *= 1.0 - probability
    return precision, dcg, ndcg, err


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", required=True)
    parser.add_argument("--index", required=True)
    parser.add_argument("--queries", required=True)
    parser.add_argument("--qrels", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--k", type=int, default=10)
    parser.add_argument("--depth", type=int, default=1000)
    args = parser.parse_args()

    qrels = load_qrels(args.qrels)
    rows = []
    aggregate = {"baseline": [0.0] * 4, "tfidf": [0.0] * 4}
    queries = load_queries(args.queries)
    for query_id, query in queries:
        ranked = search(args.binary, args.index, query, args.depth)
        baseline = sorted(ranked)
        for name, result in (("baseline", baseline), ("tfidf", ranked)):
            values = metrics(result, qrels.get(query_id, {}), args.k)
            aggregate[name] = [a + b for a, b in zip(aggregate[name], values)]
            rows.append((query_id, name, *values))

    count = len(queries) or 1
    with Path(args.out).open("w", encoding="utf-8") as output:
        output.write("query\tmodel\tP@10\tDCG@10\tNDCG@10\tERR@10\n")
        for row in rows:
            output.write("\t".join([row[0], row[1], *(f"{value:.6f}" for value in row[2:])]) + "\n")

    print("model\tP@10\tDCG@10\tNDCG@10\tERR@10")
    for name in ("baseline", "tfidf"):
        values = [value / count for value in aggregate[name]]
        print(name + "\t" + "\t".join(f"{value:.6f}" for value in values))


if __name__ == "__main__":
    main()
