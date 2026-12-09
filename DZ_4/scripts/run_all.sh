#!/bin/sh
# Полный прогон «с нуля»: сборка -> модульные тесты -> (опционально) эксперименты на корпусе.
#
#   scripts/run_all.sh                    только сборка и тесты (результат: test-results.txt)
#   CORPUS=../DZ_1/corpus.jsonl.gz LIMIT=10000 scripts/run_all.sh
#       + подготовка корпуса, статистика, Ципф, масштабирование, индексы, оценка качества
#       (результаты и графики — в каталоге results/)
#   Оценка качества выполняется, если заданы QUERIES и QRELS (ваши запросы и разметка).
#   Ципф/Мандельброт: MANDELBROT=1 добавляет кривую Мандельброта на графики.
set -eu
cd "$(dirname "$0")/.."
make clean >/dev/null
make all
echo "=== UNIT TESTS ===" | tee test-results.txt
status=0
./test_lab3 > test-results.tmp 2>&1 || status=$?
cat test-results.tmp | tee -a test-results.txt
rm -f test-results.tmp

if [ -n "${CORPUS:-}" ]; then
    R="${RESULTS_DIR:-results}"
    LIMIT="${LIMIT:-0}"
    MPLCONFIGDIR="${MPLCONFIGDIR:-${TMPDIR:-/tmp}/dz4_matplotlib_cache}"
    export MPLCONFIGDIR
    mkdir -p "$R"
    rm -rf "$R/idx_raw" "$R/idx_stem"
    mkdir -p "$R/idx_raw" "$R/idx_stem"
    case "$CORPUS" in
        *.jsonl|*.jsonl.gz)
            python3 tools/prepare_corpus.py "$CORPUS" "$R/corpus.tsv" --limit "$LIMIT"
            TSV="$R/corpus.tsv"
            ;;
        *) TSV="$CORPUS" ;;
    esac
    MAX_DOCS_ARGS=""
    if [ "$LIMIT" -gt 0 ]; then MAX_DOCS_ARGS="--max-docs $LIMIT"; fi
    echo "=== STATS ===" | tee "$R/stats.txt"
    ./lab3 stats --corpus "$TSV" --zipf "$R/zipf" $MAX_DOCS_ARGS | tee -a "$R/stats.txt"
    python3 tools/plot_zipf.py "$R/zipf_raw.tsv" "$R/zipf_raw.png" --title "Закон Ципфа: словоформы" ${MANDELBROT:+--mandelbrot} | tee "$R/zipf_raw_fit.txt"
    python3 tools/plot_zipf.py "$R/zipf_stem.tsv" "$R/zipf_stem.png" --title "Закон Ципфа: основы (стемминг)" ${MANDELBROT:+--mandelbrot} | tee "$R/zipf_stem_fit.txt"
    echo "=== SCALING ==="
    scripts/scaling.sh "$TSV" "$R/scaling.tsv" ${SIZES:-}
    python3 tools/plot_scaling.py "$R/scaling.tsv" "$R/scaling.png"
    echo "=== BUILD ===" | tee "$R/build.txt"
    ./lab3 build --corpus "$TSV" --out "$R/idx_raw"  --stem 0 $MAX_DOCS_ARGS | tee -a "$R/build.txt"
    ./lab3 build --corpus "$TSV" --out "$R/idx_stem" --stem 1 $MAX_DOCS_ARGS | tee -a "$R/build.txt"
    if [ -n "${QUERIES:-}" ] && [ -n "${QRELS:-}" ]; then
        echo "=== EVAL ==="
        ./lab3 eval --queries "$QUERIES" --qrels "$QRELS" \
            --raw "$R/idx_raw" --stem "$R/idx_stem" | tee "$R/eval.txt"
    fi
fi
exit $status
