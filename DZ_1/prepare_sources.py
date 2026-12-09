#!/usr/bin/env python3
"""Prepare the public Lenta.ru source file used by the laboratory work."""

from __future__ import annotations

import argparse
import shutil
import sys
import urllib.request
from pathlib import Path


LENTA_URL = (
    "https://github.com/yutkin/Lenta.Ru-News-Dataset/releases/download/"
    "v1.1/lenta-ru-news.csv.bz2"
)
MIN_EXPECTED_BYTES = 300_000_000


def human_size(value: int) -> str:
    units = ("Б", "КиБ", "МиБ", "ГиБ")
    number = float(value)
    for unit in units:
        if number < 1024 or unit == units[-1]:
            return f"{number:.1f} {unit}"
        number /= 1024
    raise AssertionError("unreachable")


def fetch_file(url: str, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    partial = destination.with_suffix(destination.suffix + ".part")
    if destination.exists() and destination.stat().st_size >= MIN_EXPECTED_BYTES:
        print(f"Исходный файл Lenta.ru уже готов: {destination}")
        return

    resume_from = partial.stat().st_size if partial.exists() else 0
    request = urllib.request.Request(
        url,
        headers={
            "User-Agent": "MAI-IR-lab/1.0 (educational corpus preparation)",
            **({"Range": f"bytes={resume_from}-"} if resume_from else {}),
        },
    )
    print("Подготавливается исходный файл Lenta.ru. Это может занять несколько минут.")
    with urllib.request.urlopen(request, timeout=60) as response:
        status = getattr(response, "status", 200)
        if resume_from and status != 206:
            resume_from = 0
        mode = "ab" if resume_from else "wb"
        received = resume_from
        with partial.open(mode) as output:
            while True:
                block = response.read(1024 * 1024)
                if not block:
                    break
                output.write(block)
                received += len(block)
                if received % (25 * 1024 * 1024) < len(block):
                    print(f"Получено: {human_size(received)}", flush=True)

    if partial.stat().st_size < MIN_EXPECTED_BYTES:
        raise RuntimeError(
            f"Получен неполный файл ({human_size(partial.stat().st_size)}). "
            "Повторите команду для продолжения."
        )
    shutil.move(partial, destination)
    print(f"Готово: {destination} ({human_size(destination.stat().st_size)})")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--url", default=LENTA_URL)
    parser.add_argument(
        "--output", type=Path, default=Path("data/lenta-ru-news.csv.bz2")
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    try:
        fetch_file(args.url, args.output)
    except KeyboardInterrupt:
        print("\nПодготовка прервана. Повторный запуск продолжит работу.", file=sys.stderr)
        return 130
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
