#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

mkdir -p results
make clean >/dev/null
make all

dict="${LEMMA_DICT:-data/lemma_dictionary.bin}"
if [[ ! -f "$dict" ]]; then
    python3 tools/build_lemma_dictionary.py \
        --output "$dict" \
        --meta data/lemma_dictionary_meta.json
fi

echo "=== C++ UNIT TESTS ===" | tee test-results.txt
./test_lr4 | tee -a test-results.txt

echo "=== CONTROLLED DEMO ==="
scripts/run_demo.sh | tee results/demo_output.txt

./lr4 eval \
    --queries data/queries.tsv \
    --qrels data/qrels.tsv \
    --raw results/demo/raw \
    --stem results/demo/stem \
    --lemma results/demo/lemma \
    --lemma-dict "$dict" \
    --k 10 \
    | tee results/eval_sample.txt

if [[ "${FULL:-0}" == "1" ]]; then
    corpus="${CORPUS:-../DZ_4/results/corpus.tsv}"
    raw_index="${RAW_INDEX:-../DZ_4/results/idx_raw}"
    stem_index="${STEM_INDEX:-../DZ_4/results/idx_stem}"
    lemma_index="${LEMMA_INDEX:-results/full/idx_lemma}"

    for required in "$corpus" "$raw_index/meta.txt" "$stem_index/meta.txt"; do
        if [[ ! -f "$required" ]]; then
            echo "Не найден необходимый файл: $required" >&2
            exit 1
        fi
    done

    mkdir -p "$lemma_index"
    if [[ "${REBUILD_LEMMA:-0}" == "1" || ! -f "$lemma_index/meta.txt" ]]; then
        echo "=== FULL LEMMA INDEX ==="
        ./lr4 build \
            --corpus "$corpus" \
            --out "$lemma_index" \
            --mode lemma \
            --lemma-dict "$dict" \
            | tee results/full_lemma_build.txt
    else
        echo "Используется существующий лемматизированный индекс: $lemma_index"
    fi

    cp "$raw_index/meta.txt" results/full_raw_meta.txt
    cp "$stem_index/meta.txt" results/full_stem_meta.txt
    cp "$lemma_index/meta.txt" results/full_lemma_meta.txt

    : > results/full_search_examples.txt
    for mode in raw stem lemma; do
        {
            echo "=== $mode ==="
            printf 'красная площадь\nмашинного обучения\nкнигой\n' | ./lr4 search \
                --raw "$raw_index" \
                --stem "$stem_index" \
                --lemma "$lemma_index" \
                --lemma-dict "$dict" \
                --mode "$mode" \
                --k 10
        } | tee -a results/full_search_examples.txt
    done

    file_size() {
        stat -f '%z' "$1" 2>/dev/null || stat -c '%s' "$1"
    }
    printf 'component\traw_bytes\tstem_bytes\tlemma_bytes\n' > results/full_index_sizes.tsv
    for component in dict.bin post.bin doclen.bin titles.bin titles.off urls.bin urls.off sources.bin sources.off meta.txt; do
        printf '%s\t%s\t%s\t%s\n' "$component" \
            "$(file_size "$raw_index/$component")" \
            "$(file_size "$stem_index/$component")" \
            "$(file_size "$lemma_index/$component")" \
            >> results/full_index_sizes.tsv
    done
fi

echo "Готово: test-results.txt и каталог results/."
