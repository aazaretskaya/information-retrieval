#!/usr/bin/env bash
# Воспроизводимый прогон: сборка -> C++-тесты -> сжатие -> проверка -> измерения -> метрики -> график.
#
#   scripts/run_all.sh                    небольшой индекс из data/source_index
#   FULL=1 scripts/run_all.sh             полный индекс ../LR_7/results/idx_spimi
#   FULL=1 FULL_INDEX=/path/index scripts/run_all.sh
#   VERIFY_FULL=1 ...                     полная проверка каждого постинга полного индекса
set -euo pipefail

cd "$(dirname "$0")/.."

make clean >/dev/null
make -j2

echo "=== C++ UNIT TESTS ===" | tee test-results.txt
status=0
./test_lr11 > test-results.tmp 2>&1 || status=$?
cat test-results.tmp | tee -a test-results.txt
rm -f test-results.tmp
if [[ "$status" -ne 0 ]]; then exit "$status"; fi

rm -rf results
mkdir -p results
touch results/.gitkeep
mkdir -p results/compressed_vb results/compressed_gamma
python3 tools/evaluate.py --binary ./lr11 --command search-original --index data/source_index --qrels data/qrels.tsv \
  --out results/quality_uncompressed.tsv | tee results/quality_uncompressed_summary.txt
for codec in vb gamma; do
  echo "=== SAMPLE: $codec ==="
  ./lr11 compress --input data/source_index --out "results/compressed_$codec" --codec "$codec" --dict-block 4 \
    | tee "results/compress_$codec.txt"
  ./lr11 verify --original data/source_index --index "results/compressed_$codec" --full \
    | tee "results/verify_$codec.txt"
  ./lr11 stats --original data/source_index --index "results/compressed_$codec" \
    | tee "results/stats_$codec.txt"
  ./lr11 decode-benchmark --original data/source_index --index "results/compressed_$codec" --sample 0 --repeat 100 \
    | tee "results/decode_$codec.tsv"
  ./lr11 benchmark --index "results/compressed_$codec" --queries data/queries.txt --repeat 20 \
    > "results/benchmark_$codec.tsv" 2> "results/benchmark_${codec}_summary.txt"
  python3 tools/evaluate.py --binary ./lr11 --index "results/compressed_$codec" --qrels data/qrels.tsv \
    --out "results/quality_$codec.tsv" | tee "results/quality_${codec}_summary.txt"
done

if [[ "${FULL:-0}" == "1" ]]; then
  full_index="${FULL_INDEX:-../LR_7/results/idx_spimi}"
  if [[ ! -f "$full_index/meta.txt" ]]; then
    echo "Полный индекс не найден: $full_index" >&2
    echo "Сначала выполните LR_7 или задайте FULL_INDEX=/путь/к/idx_spimi." >&2
    exit 1
  fi
  cp "$full_index/meta.txt" results/full_source_meta.txt
  for codec in vb gamma; do
    mkdir -p "results/full_$codec"
    echo "=== FULL: $codec ==="
    ./lr11 compress --input "$full_index" --out "results/full_$codec" --codec "$codec" --dict-block 4 \
      | tee "results/full_compress_$codec.txt"
    if [[ "${VERIFY_FULL:-0}" == "1" ]]; then verify_args=(--full); else verify_args=(--sample 2000); fi
    ./lr11 verify --original "$full_index" --index "results/full_$codec" "${verify_args[@]}" \
      | tee "results/full_verify_$codec.txt"
    ./lr11 stats --original "$full_index" --index "results/full_$codec" \
      | tee "results/full_stats_$codec.txt"
    ./lr11 decode-benchmark --original "$full_index" --index "results/full_$codec" --sample 10000 --repeat 3 \
      | tee "results/full_decode_$codec.tsv"
    ./lr11 benchmark --index "results/full_$codec" --queries data/queries.txt --repeat 5 \
      > "results/full_benchmark_$codec.tsv" 2> "results/full_benchmark_${codec}_summary.txt"
  done
fi

plot_cache="${TMPDIR:-/tmp}/lr11-matplotlib-cache"
mkdir -p "$plot_cache"
MPLBACKEND=Agg MPLCONFIGDIR="$plot_cache" python3 tools/plot_results.py --results results --out results/compression_comparison.png
echo "Готово: test-results.txt, results/ и results/compression_comparison.png"

