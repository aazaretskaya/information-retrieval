#!/usr/bin/env python3
"""Обвязка: преобразует корпус JSONL (.jsonl или .jsonl.gz) в формат для lab3.

Выходной файл: одна строка = один документ,
"заголовок<TAB>URL<TAB>источник<TAB>текст", UTF-8,
табуляции и переводы строк внутри полей заменены пробелами.
Идентификатор документа в индексе = номер строки (с нуля).
"""
import argparse
import gzip
import json
import re
import sys

WS = re.compile(r"\s+")


def open_text(path):
    if path.endswith(".gz"):
        return gzip.open(path, "rt", encoding="utf-8")
    return open(path, "r", encoding="utf-8")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("input")
    ap.add_argument("output")
    ap.add_argument("--title-field", default="title")
    ap.add_argument("--text-field", default="text")
    ap.add_argument("--url-field", default="url")
    ap.add_argument("--source-field", default="source")
    ap.add_argument("--limit", type=int, default=0, help="0 = весь корпус")
    args = ap.parse_args()

    n = skipped = 0
    sources: dict[str, int] = {}
    with open_text(args.input) as src, open(args.output, "w", encoding="utf-8", newline="\n") as dst:
        for line in src:
            line = line.strip()
            if not line:
                continue
            try:
                doc = json.loads(line)
            except json.JSONDecodeError:
                skipped += 1
                continue
            text = WS.sub(" ", str(doc.get(args.text_field, ""))).strip()
            title = WS.sub(" ", str(doc.get(args.title_field, ""))).strip()
            url = WS.sub(" ", str(doc.get(args.url_field, ""))).strip()
            source_name = WS.sub(" ", str(doc.get(args.source_field, ""))).strip()
            if not text:
                skipped += 1
                continue
            dst.write(f"{title}\t{url}\t{source_name}\t{text}\n")
            n += 1
            sources[source_name or "unknown"] = sources.get(source_name or "unknown", 0) + 1
            if n % 100_000 == 0:
                print(f"prepared: {n:,} documents", file=sys.stderr)
            if args.limit and n >= args.limit:
                break
    by_source = ", ".join(f"{name}: {count}" for name, count in sorted(sources.items()))
    print(f"documents written: {n}, skipped: {skipped}; {by_source}", file=sys.stderr)


if __name__ == "__main__":
    main()
