#!/bin/sh
# Замер зависимости времени токенизации от объёма данных.
# usage: scripts/scaling.sh CORPUS.tsv OUT.tsv [N1 N2 ...]   (N — число документов)
set -eu
CORPUS="$1"; OUT="$2"; shift 2
DICT=${LEMMA_DICT:-data/lemma_dictionary.bin}
SIZES="${*:-1000 2000 5000 10000 20000 30000 50000}"
echo "docs	text_kb	tokens	tokenize_sec	full_sec	tokenize_kb_per_sec" > "$OUT"
for n in $SIZES; do
    ./lr4 stats --corpus "$CORPUS" --lemma-dict "$DICT" --max-docs "$n" | awk -F'\t' '
        $1=="documents"{d=$2} $1=="text_kb"{k=$2} $1=="tokens"{t=$2}
        $1=="tokenize_sec"{ts=$2} $1=="full_sec"{fs=$2} $1=="tokenize_kb_per_sec"{sp=$2}
        END{printf "%s\t%s\t%s\t%s\t%s\t%s\n", d,k,t,ts,fs,sp}' >> "$OUT"
done
cat "$OUT"
