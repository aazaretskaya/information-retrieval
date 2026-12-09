#!/usr/bin/env python3
"""Validate corpus structure and the minimum size of both sources."""

from __future__ import annotations

import argparse
import gzip
import json
from collections import Counter
from pathlib import Path


REQUIRED_FIELDS = {"id", "source", "language", "title", "url", "text", "metadata"}


def validate(corpus_path: Path, min_wiki: int, min_lenta: int) -> Counter[str]:
    counts: Counter[str] = Counter()
    errors: list[str] = []
    with gzip.open(corpus_path, "rt", encoding="utf-8") as source:
        for line_number, line in enumerate(source, start=1):
            try:
                document = json.loads(line)
            except json.JSONDecodeError as exc:
                errors.append(f"строка {line_number}: некорректный JSON ({exc})")
                if len(errors) >= 20:
                    break
                continue
            missing = REQUIRED_FIELDS - document.keys()
            if missing:
                errors.append(
                    f"строка {line_number}: отсутствуют поля {', '.join(sorted(missing))}"
                )
            source_name = document.get("source")
            if source_name not in {"ruwiki", "lenta"}:
                errors.append(f"строка {line_number}: неизвестный source={source_name!r}")
            else:
                counts[source_name] += 1
            for field in ("id", "title", "url", "text"):
                if not isinstance(document.get(field), str) or not document.get(field):
                    errors.append(f"строка {line_number}: поле {field!r} пусто")
            if not isinstance(document.get("metadata"), dict):
                errors.append(f"строка {line_number}: metadata должно быть объектом")
            if len(errors) >= 20:
                break

    if counts["ruwiki"] < min_wiki:
        errors.append(
            f"Wikipedia: {counts['ruwiki']} документов, требуется не менее {min_wiki}"
        )
    if counts["lenta"] < min_lenta:
        errors.append(
            f"Lenta.ru: {counts['lenta']} документов, требуется не менее {min_lenta}"
        )
    if errors:
        raise ValueError("Проверка не пройдена:\n- " + "\n- ".join(errors))
    return counts


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--corpus", type=Path, default=Path("corpus.jsonl.gz"))
    parser.add_argument("--min-wiki", type=int, default=1_400_000)
    parser.add_argument("--min-lenta", type=int, default=500_001)
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    counts = validate(args.corpus, args.min_wiki, args.min_lenta)
    total = sum(counts.values())
    print("Проверка пройдена.")
    print(f"Wikipedia: {counts['ruwiki']:,}".replace(",", " "))
    print(f"Lenta.ru: {counts['lenta']:,}".replace(",", " "))
    print(f"Всего: {total:,}".replace(",", " "))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
