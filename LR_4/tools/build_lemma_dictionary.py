#!/usr/bin/env python3
"""Создаёт бинарный словарь LR_4: словоформа -> наиболее вероятная лемма.

Источник по умолчанию — установленный словарь pymorphy3-dicts-ru (OpenCorpora).
Для тестов можно передать --from-tsv FILE со строками form<TAB>lemma.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path

MAGIC = b"LR4LEM1\0"
MAX_BYTES = 256


def normalize(text: str) -> str:
    return text.strip().lower().replace("ё", "е")


def from_tsv(path: Path) -> tuple[dict[str, str], dict[str, str]]:
    entries: dict[str, str] = {}
    for number, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not raw or raw.startswith("#"):
            continue
        fields = raw.split("\t")
        if len(fields) != 2:
            raise ValueError(f"{path}:{number}: expected form<TAB>lemma")
        form, lemma = map(normalize, fields)
        if not form or not lemma:
            raise ValueError(f"{path}:{number}: empty form or lemma")
        entries[form] = lemma
    return entries, {"source": str(path), "kind": "tsv"}


def from_pymorphy() -> tuple[dict[str, str], dict[str, str]]:
    import pymorphy3
    import pymorphy3_dicts_ru

    morph = pymorphy3.MorphAnalyzer()
    entries: dict[str, str] = {}
    for word in morph.dictionary.words.iterkeys():
        form = normalize(word)
        if not form or form in entries:
            continue
        lemma = normalize(morph.parse(word)[0].normal_form)
        fb, lb = form.encode("utf-8"), lemma.encode("utf-8")
        if len(fb) <= MAX_BYTES and len(lb) <= MAX_BYTES:
            entries[form] = lemma
    meta = {
        "source": "OpenCorpora dictionary distributed as pymorphy3-dicts-ru",
        "pymorphy3": pymorphy3.__version__,
        "pymorphy3_dicts_ru": pymorphy3_dicts_ru.__version__,
        "dictionary_path": str(morph.dictionary.path),
    }
    return entries, meta


def write_binary(entries: dict[str, str], output: Path) -> str:
    ordered = sorted(entries.items(), key=lambda item: item[0].encode("utf-8"))
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("wb") as stream:
        stream.write(MAGIC)
        stream.write(struct.pack("<I", len(ordered)))
        for form, lemma in ordered:
            fb, lb = form.encode("utf-8"), lemma.encode("utf-8")
            if not fb or not lb or len(fb) > MAX_BYTES or len(lb) > MAX_BYTES:
                raise ValueError(f"invalid entry: {form!r} -> {lemma!r}")
            stream.write(struct.pack("<HH", len(fb), len(lb)))
            stream.write(fb)
            stream.write(lb)
    return hashlib.sha256(output.read_bytes()).hexdigest()


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--from-tsv", type=Path)
    parser.add_argument("--meta", type=Path)
    args = parser.parse_args()

    entries, meta = from_tsv(args.from_tsv) if args.from_tsv else from_pymorphy()
    digest = write_binary(entries, args.output)
    meta.update({"entries": len(entries), "sha256": digest, "format": "LR4LEM1"})
    if args.meta:
        args.meta.parent.mkdir(parents=True, exist_ok=True)
        args.meta.write_text(json.dumps(meta, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"entries\t{len(entries)}")
    print(f"bytes\t{args.output.stat().st_size}")
    print(f"sha256\t{digest}")


if __name__ == "__main__":
    main()
