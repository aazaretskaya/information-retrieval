#!/usr/bin/env python3
"""Calculate reproducible statistics for the two-source corpus."""

from __future__ import annotations

import argparse
import gzip
import json
import re
from collections import Counter
from pathlib import Path


def safe_average(value: int, count: int) -> float:
    return value / count if count else 0.0


def calculate_statistics(
    corpus_path: Path, wiki_source: Path, lenta_source: Path
) -> dict:
    counts: Counter[str] = Counter()
    record_bytes: Counter[str] = Counter()
    text_characters: Counter[str] = Counter()
    text_bytes: Counter[str] = Counter()
    text_words: Counter[str] = Counter()

    with gzip.open(corpus_path, "rt", encoding="utf-8") as source:
        for line_number, line in enumerate(source, start=1):
            try:
                document = json.loads(line)
            except json.JSONDecodeError as exc:
                raise ValueError(f"Некорректный JSON в строке {line_number}: {exc}") from exc
            source_name = document["source"]
            text = document["text"]
            counts[source_name] += 1
            record_bytes[source_name] += len(line.encode("utf-8"))
            text_characters[source_name] += len(text)
            text_bytes[source_name] += len(text.encode("utf-8"))
            text_words[source_name] += len(re.findall(r"\S+", text))

    source_sizes = {
        "ruwiki": wiki_source.stat().st_size,
        "lenta": lenta_source.stat().st_size,
    }
    total_documents = sum(counts.values())
    total_source_bytes = sum(source_sizes.values())
    total_text_bytes = sum(text_bytes.values())
    total_words = sum(text_words.values())
    return {
        "schema_version": 2,
        "units": {
            "document_count": "documents",
            "size": "bytes",
            "word_count": "words",
            "character_count": "characters",
        },
        "corpus_file_size_bytes": corpus_path.stat().st_size,
        "documents_total_count": total_documents,
        "text_characters_total_count": sum(text_characters.values()),
        "text_bytes_total": total_text_bytes,
        "text_words_total_count": total_words,
        "source_files_size_bytes_total": total_source_bytes,
        "average_source_bytes_per_document_total": safe_average(
            total_source_bytes, total_documents
        ),
        "average_extracted_text_words_total": safe_average(total_words, total_documents),
        "average_extracted_text_size_bytes_total": safe_average(
            total_text_bytes, total_documents
        ),
        "sources": {
            name: {
                "document_count": counts[name],
                "source_file_size_bytes": source_sizes[name],
                "serialized_records_size_bytes": record_bytes[name],
                "extracted_text_size_bytes": text_bytes[name],
                "extracted_text_word_count": text_words[name],
                "extracted_text_character_count": text_characters[name],
                "average_source_bytes_per_document": safe_average(
                    source_sizes[name], counts[name]
                ),
                "average_extracted_text_words": safe_average(
                    text_words[name], counts[name]
                ),
                "average_extracted_text_size_bytes": safe_average(
                    text_bytes[name], counts[name]
                ),
                "average_extracted_text_characters": safe_average(
                    text_characters[name], counts[name]
                ),
            }
            for name in ("ruwiki", "lenta")
        },
    }


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--corpus", type=Path, default=Path("corpus.jsonl.gz"))
    parser.add_argument(
        "--wiki-source",
        type=Path,
        default=Path("vikipedia/ruwiki-latest-pages-articles.xml.bz2"),
    )
    parser.add_argument(
        "--lenta-source",
        type=Path,
        default=Path("data/lenta-ru-news.csv.bz2"),
    )
    parser.add_argument("--output", type=Path, default=Path("statistics.json"))
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    result = calculate_statistics(args.corpus, args.wiki_source, args.lenta_source)
    payload = json.dumps(result, ensure_ascii=False, indent=2) + "\n"
    args.output.write_text(payload, encoding="utf-8")
    print(payload, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
