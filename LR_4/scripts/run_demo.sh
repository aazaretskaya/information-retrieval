#!/bin/sh
set -eu
cd "$(dirname "$0")/.."

make all
DEMO=results/demo
rm -rf "$DEMO"
mkdir -p "$DEMO/raw" "$DEMO/stem" "$DEMO/lemma"

./lr4 build --corpus data/sample_corpus.tsv --out "$DEMO/raw" --mode raw --block-postings 8
./lr4 build --corpus data/sample_corpus.tsv --out "$DEMO/stem" --mode stem --block-postings 8
./lr4 build --corpus data/sample_corpus.tsv --out "$DEMO/lemma" --mode lemma \
  --lemma-dict data/lemma_dictionary.bin --block-postings 8

for MODE in raw stem lemma; do
  echo "=== $MODE ==="
  printf 'книгой\nмашинного обучения\nстали\nорган слуха\n' | \
    ./lr4 search --raw "$DEMO/raw" --stem "$DEMO/stem" --lemma "$DEMO/lemma" \
      --lemma-dict data/lemma_dictionary.bin --mode "$MODE" --k 5
done
