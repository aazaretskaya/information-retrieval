#!/usr/bin/env python3
"""Build a UTF-8 JSONL corpus from Russian Wikipedia and Lenta.ru."""

from __future__ import annotations

import argparse
import bz2
import csv
import gzip
import hashlib
import html
import json
import re
import sys
import urllib.parse
import xml.etree.ElementTree as ET
from collections.abc import Iterator
from pathlib import Path
from typing import TextIO


MIN_WIKI_CHARS = 1000
MIN_LENTA_CHARS = 100
PROGRESS_STEP = 50_000


def clean_space(value: str | None) -> str:
    return re.sub(r"\s+", " ", html.unescape(value or "")).strip()


def clean_wikitext(value: str) -> str:
    value = re.sub(r"<!--.*?-->", " ", value, flags=re.S)
    value = re.sub(r"<ref\b[^>]*>.*?</ref\s*>", " ", value, flags=re.S | re.I)
    value = re.sub(r"<ref\b[^>]*/\s*>", " ", value, flags=re.I)
    value = re.sub(r"<[^>]+>", " ", value)
    previous = None
    while previous != value:
        previous = value
        value = re.sub(r"\{\{(?:[^{}]|\{[^{}]*\})*\}\}", " ", value)
    value = re.sub(r"\[\[(?:[^\]|]+\|)?([^\]]+)\]\]", r"\1", value)
    value = re.sub(r"\[https?://\S+\s+([^\]]+)\]", r"\1", value)
    value = re.sub(r"https?://\S+", " ", value)
    value = re.sub(r"'{2,}", "", value)
    value = re.sub(r"^\s*[#*:;]+\s*", "", value, flags=re.M)
    value = re.sub(r"[{}\[\]|]", " ", value)
    return clean_space(value)


def local_name(tag: str) -> str:
    return tag.rsplit("}", 1)[-1]


def direct_child_text(element: ET.Element, name: str) -> str:
    for child in element:
        if local_name(child.tag) == name:
            return child.text or ""
    return ""


def descendant_text(element: ET.Element, name: str) -> str:
    for child in element.iter():
        if local_name(child.tag) == name:
            return child.text or ""
    return ""


def wiki_documents(path: Path, limit: int) -> Iterator[dict]:
    """Yield content pages without loading the XML source into memory."""
    count = 0
    with bz2.open(path, "rb") as source:
        for _, element in ET.iterparse(source, events=("end",)):
            if local_name(element.tag) != "page":
                continue
            title = direct_child_text(element, "title")
            namespace = direct_child_text(element, "ns")
            page_id = direct_child_text(element, "id")
            raw_text = descendant_text(element, "text")
            is_redirect = any(local_name(child.tag) == "redirect" for child in element)
            if not is_redirect:
                is_redirect = bool(
                    re.match(r"^\s*#(?:redirect|перенаправление)\b", raw_text, re.I)
                )
            categories = re.findall(
                r"\[\[\s*Категория:([^\]|#]+)", raw_text, flags=re.I
            )
            text = clean_wikitext(raw_text)
            if namespace == "0" and not is_redirect and len(text) >= MIN_WIKI_CHARS:
                yield {
                    "id": f"ruwiki:{page_id}",
                    "source": "ruwiki",
                    "language": "ru",
                    "title": clean_space(title),
                    "url": "https://ru.wikipedia.org/wiki/"
                    + urllib.parse.quote(title.replace(" ", "_")),
                    "text": text,
                    "metadata": {"categories": [clean_space(x) for x in categories[:30]]},
                }
                count += 1
            element.clear()
            if count >= limit:
                break


def set_max_csv_field_size() -> None:
    limit = sys.maxsize
    while True:
        try:
            csv.field_size_limit(limit)
            return
        except OverflowError:
            limit //= 10


def open_text_source(path: Path) -> TextIO:
    if path.suffix == ".bz2":
        return bz2.open(path, "rt", encoding="utf-8", newline="")
    if path.suffix == ".gz":
        return gzip.open(path, "rt", encoding="utf-8", newline="")
    return path.open("r", encoding="utf-8", newline="")


def lenta_documents(path: Path, limit: int) -> Iterator[dict]:
    """Yield normalized Lenta.ru news records from CSV, CSV.GZ or CSV.BZ2."""
    set_max_csv_field_size()
    emitted = 0
    with open_text_source(path) as source:
        reader = csv.DictReader(source)
        required = {"url", "title", "text"}
        fields = set(reader.fieldnames or [])
        missing = required - fields
        if missing:
            raise ValueError(
                "В файле Lenta.ru отсутствуют обязательные столбцы: "
                + ", ".join(sorted(missing))
            )
        for row_number, row in enumerate(reader, start=2):
            url = clean_space(row.get("url"))
            title = clean_space(row.get("title"))
            text = clean_space(row.get("text"))
            if not url or not title or len(text) < MIN_LENTA_CHARS:
                continue
            key = hashlib.sha1(url.encode("utf-8")).hexdigest()
            metadata = {
                "date": clean_space(row.get("date")),
                "topic": clean_space(row.get("topic")),
                "tags": clean_space(row.get("tags")),
                "source_row": row_number,
            }
            yield {
                "id": f"lenta:{key}",
                "source": "lenta",
                "language": "ru",
                "title": title,
                "url": url,
                "text": text,
                "metadata": metadata,
            }
            emitted += 1
            if emitted >= limit:
                break


def write_documents(output: TextIO, documents: Iterator[dict], start: int = 0) -> int:
    total = start
    for document in documents:
        output.write(json.dumps(document, ensure_ascii=False, separators=(",", ":")) + "\n")
        total += 1
        if total % PROGRESS_STEP == 0:
            print(f"Записано документов: {total:,}".replace(",", " "), flush=True)
    return total


def build_corpus(
    wiki_source: Path,
    lenta_source: Path,
    output_path: Path,
    wiki_limit: int,
    lenta_limit: int,
    compresslevel: int = 1,
) -> int:
    for path, label in ((wiki_source, "Wikipedia"), (lenta_source, "Lenta.ru")):
        if not path.is_file():
            raise FileNotFoundError(f"Не найден исходный файл {label}: {path}")
    output_path.parent.mkdir(parents=True, exist_ok=True)
    total = 0
    counts = {"ruwiki": 0, "lenta": 0}
    with gzip.open(
        output_path, "wt", encoding="utf-8", compresslevel=compresslevel
    ) as output:
        before = total
        total = write_documents(output, wiki_documents(wiki_source, wiki_limit), total)
        counts["ruwiki"] = total - before
        before = total
        total = write_documents(output, lenta_documents(lenta_source, lenta_limit), total)
        counts["lenta"] = total - before
    print(
        "Готово: "
        f"Wikipedia — {counts['ruwiki']:,}, "
        f"Lenta.ru — {counts['lenta']:,}, "
        f"всего — {total:,}.".replace(",", " ")
    )
    return total


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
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
    parser.add_argument("--output", type=Path, default=Path("corpus.jsonl.gz"))
    parser.add_argument("--wiki-limit", type=int, default=1_500_000)
    parser.add_argument("--lenta-limit", type=int, default=800_975)
    parser.add_argument("--compresslevel", type=int, choices=range(1, 10), default=1)
    args = parser.parse_args()
    if args.wiki_limit < 1 or args.lenta_limit < 1:
        parser.error("лимиты должны быть положительными")
    return args


def main() -> int:
    args = parse_args()
    build_corpus(
        args.wiki_source,
        args.lenta_source,
        args.output,
        args.wiki_limit,
        args.lenta_limit,
        args.compresslevel,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
