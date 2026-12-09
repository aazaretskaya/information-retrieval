#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

make clean
make -j2
./test_lr13 | tee test-results.txt

mkdir -p results/sample_index
./lr13 build \
  --corpus data/corpus.tsv \
  --out results/sample_index \
  --stem 1 \
  --block-postings 4 \
  | tee results/build_sample.txt

./lr13 benchmark \
  --index results/sample_index \
  --queries data/queries.txt \
  --repeat 20 \
  --k 10 \
  > results/benchmark_sample.tsv \
  2> results/benchmark_sample_summary.txt

python3 tools/evaluate.py \
  --binary ./lr13 \
  --index results/sample_index \
  --queries data/queries.tsv \
  --qrels data/qrels.tsv \
  --out results/quality.tsv \
  | tee results/quality_summary.txt

if [[ "${FULL:-0}" == "1" ]]; then
  full_index="${FULL_INDEX:-../DZ_4/results/idx_stem}"
  if [[ ! -f "$full_index/meta.txt" ]]; then
    echo "Полный индекс не найден: $full_index" >&2
    exit 1
  fi
  full_norms="${FULL_NORMS:-results/full_norms.bin}"
  cp "$full_index/meta.txt" results/full_source_meta.txt
  ./lr13 norms --index "$full_index" --out "$full_norms" | tee results/norms_full.txt
  ./lr13 benchmark \
    --index "$full_index" \
    --norms "$full_norms" \
    --queries data/queries.txt \
    --repeat 5 \
    --k 10 \
    > results/benchmark_full.tsv \
    2> results/benchmark_full_summary.txt
  printf 'красная площадь\n' | ./lr13 search \
    --index "$full_index" \
    --norms "$full_norms" \
    --k 10 \
    > results/search_full_example.txt
fi

echo "Готово: тесты и результаты находятся в test-results.txt и results/."
