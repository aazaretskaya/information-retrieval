#!/usr/bin/env python3
"""Создаёт воспроизводимый синтетический корпус для сравнения двух пересечений."""
import argparse
from pathlib import Path


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--documents", type=int, default=50_000)
    args = parser.parse_args()
    if args.documents < 1:
        raise SystemExit("--documents должен быть положительным")

    args.out.parent.mkdir(parents=True, exist_ok=True)
    with args.out.open("w", encoding="utf-8") as stream:
        for doc_id in range(args.documents):
            terms = ["common"]
            if doc_id % 997 == 0:
                terms.append("rare")
            if doc_id % 101 == 0:
                terms.append("middle")
            stream.write(
                f"Synthetic {doc_id}\thttps://example.test/{doc_id}\tsynthetic\t"
                f"{' '.join(terms)}\n"
            )


if __name__ == "__main__":
    main()
