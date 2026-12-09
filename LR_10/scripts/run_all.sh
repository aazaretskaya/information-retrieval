#!/usr/bin/env bash
# Воспроизводимый прогон: сборка -> C++-тесты -> контрольный индекс -> метрики.
set -euo pipefail

cd "$(dirname "$0")/.."

make clean
make -j2
./test_lr10 | tee test-results.txt

mkdir -p results/sample_index
./lr10 build \
  --corpus data/corpus.tsv \
  --out results/sample_index \
  --stem 1 \
  --block-coordinates 3 \
  | tee results/build_sample.txt

./lr10 stats --index results/sample_index | tee results/stats_sample.txt
./lr10 verify --index results/sample_index | tee results/verify_sample.txt

./lr10 benchmark \
  --index results/sample_index \
  --queries data/queries.txt \
  --repeat 20 \
  > results/benchmark_sample.tsv \
  2> results/benchmark_sample_summary.txt

python3 tools/evaluate.py \
  --binary ./lr10 \
  --index results/sample_index \
  --qrels data/qrels.tsv \
  --out results/quality.tsv \
  | tee results/quality_summary.txt

if [[ "${FULL:-0}" == "1" ]]; then
  corpus="${CORPUS:-../DZ_4/results/corpus.tsv}"
  output="${FULL_INDEX:-results/full_index}"
  block="${BLOCK_COORDINATES:-5000000}"
  max_docs="${MAX_DOCS:-0}"
  if [[ ! -f "$corpus" ]]; then
    echo "Полный корпус не найден: $corpus" >&2
    exit 1
  fi
  mkdir -p "$output"
  ./lr10 build \
    --corpus "$corpus" \
    --out "$output" \
    --stem 1 \
    --max-docs "$max_docs" \
    --block-coordinates "$block" \
    | tee results/build_full.txt
  ./lr10 stats --index "$output" | tee results/stats_full.txt
  ./lr10 verify --index "$output" --sample 1000 | tee results/verify_full.txt
  ./lr10 benchmark \
    --index "$output" \
    --queries data/queries.txt \
    --repeat 5 \
    > results/benchmark_full.tsv \
    2> results/benchmark_full_summary.txt
fi

echo "Готово: test-results.txt и каталог results/."
