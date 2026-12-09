#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

if ! command -v pandoc >/dev/null 2>&1; then
  echo "Для сборки отчёта требуется pandoc." >&2
  exit 1
fi

pandoc REPORT.md -o REPORT.pdf --pdf-engine=xelatex
echo "Создан REPORT.pdf"
