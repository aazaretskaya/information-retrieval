#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

make clean
make -j2
./test_lr12 | tee test-results.txt

mkdir -p results
make clean
make CXXFLAGS="-O1 -g -std=c++17 -Wall -Wextra -Wpedantic -fsanitize=undefined -fno-omit-frame-pointer" -j2
./test_lr12 > results/sanitizer.txt
make clean
make -j2

mkdir -p results/sample_index
./lr12 build \
  --corpus data/corpus.tsv \
  --out results/sample_index \
  --stem 1 \
  --algo spimi \
  --block-postings 3 > results/build_sample.txt

./lr12 verify --index results/sample_index | tee results/verify_sample.txt
./lr12 stats --index results/sample_index > results/stats_sample.txt
./lr12 benchmark \
  --index results/sample_index \
  --queries data/queries.txt \
  --mode compare \
  --repeat 20 \
  > results/benchmark_sample.tsv \
  2> results/benchmark_sample_summary.txt

python3 tools/evaluate.py \
  --binary ./lr12 \
  --index results/sample_index \
  --qrels data/qrels.tsv \
  --mode linear \
  --out results/quality_linear.tsv \
  | tee results/quality_linear_summary.txt
python3 tools/evaluate.py \
  --binary ./lr12 \
  --index results/sample_index \
  --qrels data/qrels.tsv \
  --mode skip \
  --out results/quality_skip.tsv \
  | tee results/quality_skip_summary.txt

# Контролируемый случай с длинным и редким списками: здесь прыжки обязаны
# реально использоваться, что видно по postings_skipped и skips_taken.
python3 tools/generate_benchmark_corpus.py \
  --out results/synthetic_corpus.tsv \
  --documents 50000
mkdir -p results/synthetic_index
./lr12 build \
  --corpus results/synthetic_corpus.tsv \
  --out results/synthetic_index \
  --stem 0 \
  --algo spimi \
  --block-postings 100000 > results/build_synthetic.txt
./lr12 verify --index results/synthetic_index | tee results/verify_synthetic.txt
./lr12 stats --index results/synthetic_index > results/stats_synthetic.txt
./lr12 benchmark \
  --index results/synthetic_index \
  --queries data/benchmark_queries.txt \
  --mode compare \
  --repeat 100 \
  > results/benchmark_synthetic.tsv \
  2> results/benchmark_synthetic_summary.txt
MPLCONFIGDIR="${TMPDIR:-/tmp}/lr12-matplotlib" MPLBACKEND=Agg python3 tools/plot_benchmark.py \
  --input results/benchmark_synthetic.tsv \
  --output results/benchmark_comparison.png

if [[ "${FULL:-0}" == "1" ]]; then
  full_index="${FULL_INDEX:-../LR_7/results/idx_spimi}"
  if [[ ! -f "$full_index/meta.txt" ]]; then
    echo "Полный индекс не найден: $full_index" >&2
    exit 1
  fi
  ./lr12 augment --index "$full_index" > results/augment_full.txt
  ./lr12 verify --index "$full_index" > results/verify_full.txt
  ./lr12 stats --index "$full_index" > results/stats_full.txt
  ./lr12 benchmark \
    --index "$full_index" \
    --queries data/queries.txt \
    --mode compare \
    --repeat 5 \
    > results/benchmark_full.tsv \
    2> results/benchmark_full_summary.txt
fi

echo "Готово: тесты и результаты находятся в test-results.txt и results/."
