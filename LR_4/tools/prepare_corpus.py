#!/usr/bin/env python3
"""Обвязка: преобразует корпус JSONL (.jsonl или .jsonl.gz) в формат для lr4.

Выходной файл: одна строка = один документ, "заголовок<TAB>текст", UTF-8,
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
    ap.add_argument("--limit", type=int, default=0, help="0 = весь корпус")
    args = ap.parse_args()

    n = skipped = 0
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
            if not text:
                skipped += 1
                continue
            dst.write(f"{title}\t{text}\n")
            n += 1
            if args.limit and n >= args.limit:
                break
    print(f"documents written: {n}, skipped: {skipped}", file=sys.stderr)


if __name__ == "__main__":
    main()
