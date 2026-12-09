#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

make clean
make -j2
./test_lr9 | tee test-results.txt

rm -rf results
mkdir -p results/sample_index
touch results/.gitkeep
./lr9 build \
  --corpus data/corpus.tsv \
  --out results/sample_index \
  --stem 1 \
  --algo spimi \
  --block-postings 3 > results/build_sample.txt

./lr9 benchmark \
  --index results/sample_index \
  --synonyms data/synonyms.tsv \
  --expand 0 \
  --queries data/queries.txt \
  --repeat 20 \
  > results/benchmark_baseline.tsv \
  2> results/benchmark_baseline_summary.txt

./lr9 benchmark \
  --index results/sample_index \
  --synonyms data/synonyms.tsv \
  --expand 1 \
  --queries data/queries.txt \
  --repeat 20 \
  > results/benchmark_synonyms.tsv \
  2> results/benchmark_synonyms_summary.txt

python3 tools/evaluate.py \
  --binary ./lr9 \
  --index results/sample_index \
  --synonyms data/synonyms.tsv \
  --expand 0 \
  --qrels data/qrels.tsv \
  --out results/quality_baseline.tsv \
  | tee results/quality_baseline_summary.txt

python3 tools/evaluate.py \
  --binary ./lr9 \
  --index results/sample_index \
  --synonyms data/synonyms.tsv \
  --expand 1 \
  --qrels data/qrels.tsv \
  --out results/quality_synonyms.tsv \
  | tee results/quality_synonyms_summary.txt

if [[ "${FULL:-0}" == "1" ]]; then
  full_index="${FULL_INDEX:-../LR_7/results/idx_spimi}"
  if [[ ! -f "$full_index/meta.txt" && -f "../LR_7_Wikipedia_Lenta/results/idx_spimi/meta.txt" ]]; then
    full_index="../LR_7_Wikipedia_Lenta/results/idx_spimi"
  fi
  if [[ ! -f "$full_index/meta.txt" ]]; then
    echo "Полный индекс не найден: $full_index" >&2
    echo "Сначала выполните полный прогон LR_7 либо укажите FULL_INDEX=/путь/к/idx_spimi." >&2
    exit 1
  fi
  cp "$full_index/meta.txt" results/full_index_meta.txt
  ./lr9 benchmark \
    --index "$full_index" \
    --synonyms data/synonyms.tsv \
    --expand 1 \
    --queries data/queries.txt \
    --repeat 5 \
    > results/benchmark_full.tsv \
    2> results/benchmark_full_summary.txt
  printf 'поиск AND индекс\nмашинное AND обучение\n' | \
    ./lr9 search --index "$full_index" --synonyms data/synonyms.tsv --expand 1 --limit 10 \
    > results/search_full_sample.txt
fi

echo "Готово: тесты и результаты находятся в test-results.txt и results/."
