#!/bin/sh
# Замер времени построения индекса от объёма корпуса для обоих алгоритмов.
# usage: scripts/scaling.sh CORPUS.tsv OUT.tsv [STEM] [N1 N2 ...]   (N — число документов)
set -eu
CORPUS="$1"; OUT="$2"; STEM="${3:-1}"; shift 3 2>/dev/null || shift $#
SIZES="${*:-1000 5000 10000 30000 50000 100000}"
BLOCK="${BLOCK:-20000000}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
echo "docs	algo	build_sec	merge_sec	blocks	terms	postings	index_bytes" > "$OUT"
for n in $SIZES; do
    for algo in spimi bsbi; do
        rm -rf "$TMP/idx"; mkdir -p "$TMP/idx"
        ./lr7 build --corpus "$CORPUS" --out "$TMP/idx" --stem "$STEM" --algo "$algo" \
            --max-docs "$n" --block-postings "$BLOCK" > "$TMP/build.txt"
        bytes=$(./lr7 stats --index "$TMP/idx" | awk -F'\t' '$1=="index_bytes"{print $2}')
        awk -F'\t' -v n="$n" -v a="$algo" -v b="$bytes" '
            $1=="build_sec"{bs=$2} $1=="merge_sec"{ms=$2} $1=="blocks"{bl=$2}
            $1=="terms"{t=$2} $1=="postings"{p=$2}
            END{printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", n,a,bs,ms,bl,t,p,b}' "$TMP/build.txt" >> "$OUT"
    done
done
cat "$OUT"
