#!/bin/sh
# Полный прогон «с нуля»: сборка -> модульные тесты -> эксперименты на вашем корпусе.
#
#   scripts/run_all.sh                          корпус по умолчанию: ../../Information_search/DZ_1/corpus.jsonl.gz
#   CORPUS=/путь/corpus.jsonl.gz scripts/run_all.sh
#   CORPUS=/путь/corpus.tsv scripts/run_all.sh  готовый TSV
#   CORPUS=none scripts/run_all.sh              только сборка и тесты
#   Переменные: STEM=1|0 (стемминг, по умолчанию 1), BLOCK=20000000 (постингов в блоке),
#               LIMIT=0 (0 = весь корпус), SIZES="1000 5000 ...", FULL=1 (полная проверка)
# Результаты: test-results.txt и каталог results/.
set -eu
cd "$(dirname "$0")/.."
CORPUS="${CORPUS:-../../Information_search/DZ_1/corpus.jsonl.gz}"
STEM="${STEM:-1}"
BLOCK="${BLOCK:-20000000}"
LIMIT="${LIMIT:-0}"

make clean >/dev/null
make all
echo "=== UNIT TESTS ===" | tee test-results.txt
status=0
./test_lr7 > test-results.tmp 2>&1 || status=$?
cat test-results.tmp | tee -a test-results.txt
rm -f test-results.tmp

if [ "$CORPUS" != "none" ]; then
    if [ ! -f "$CORPUS" ]; then
        echo "Не найден корпус: $CORPUS" >&2
        echo "Укажите CORPUS=/путь/corpus.jsonl.gz или CORPUS=none для одних тестов." >&2
        exit 1
    fi
    R="${RESULTS_DIR:-results}"
    rm -rf "$R"; mkdir -p "$R/idx_spimi" "$R/idx_bsbi"
    case "$CORPUS" in
        *.jsonl|*.jsonl.gz)
            python3 tools/prepare_corpus.py "$CORPUS" "$R/corpus.tsv" --limit "$LIMIT"
            TSV="$R/corpus.tsv"
            ;;
        *) TSV="$CORPUS" ;;
    esac
    MAX_DOCS_ARGS=""
    if [ "$LIMIT" -gt 0 ]; then MAX_DOCS_ARGS="--max-docs $LIMIT"; fi
    echo "=== BUILD SPIMI ===" | tee "$R/build_spimi.txt"
    ./lr7 build --corpus "$TSV" --out "$R/idx_spimi" --stem "$STEM" --algo spimi \
        --block-postings "$BLOCK" $MAX_DOCS_ARGS | tee -a "$R/build_spimi.txt"
    echo "=== BUILD BSBI ===" | tee "$R/build_bsbi.txt"
    ./lr7 build --corpus "$TSV" --out "$R/idx_bsbi" --stem "$STEM" --algo bsbi \
        --block-postings "$BLOCK" $MAX_DOCS_ARGS | tee -a "$R/build_bsbi.txt"
    echo "=== STATS ===" | tee "$R/stats.txt"
    ./lr7 stats --index "$R/idx_spimi" | tee -a "$R/stats.txt"
    echo "=== VERIFY ===" | tee "$R/verify.txt"
    for algo in spimi bsbi; do
        echo "-- $algo" | tee -a "$R/verify.txt"
        if [ -n "${FULL:-}" ]; then
            ./lr7 verify --index "$R/idx_$algo" --corpus "$TSV" --sample 1000 --full | tee -a "$R/verify.txt" || status=1
        else
            ./lr7 verify --index "$R/idx_$algo" --corpus "$TSV" --sample 1000 | tee -a "$R/verify.txt" || status=1
        fi
    done
    echo "=== SCALING ==="
    BLOCK="$BLOCK" scripts/scaling.sh "$TSV" "$R/build_scaling.tsv" "$STEM" ${SIZES:-}
    MPLCONFIGDIR="${MPLCONFIGDIR:-${TMPDIR:-/tmp}/lr7_matplotlib_cache}"
    export MPLCONFIGDIR
    python3 tools/plot_build.py "$R/build_scaling.tsv" "$R/build_scaling.png"
fi
exit $status
