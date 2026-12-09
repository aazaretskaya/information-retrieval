#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."
mkdir -p output/pdf

pandoc REPORT.md \
  --from markdown+raw_tex \
  --pdf-engine=xelatex \
  --number-sections=false \
  -o output/pdf/REPORT.pdf

cp output/pdf/REPORT.pdf REPORT.pdf
echo "Созданы REPORT.pdf и output/pdf/REPORT.pdf"
