#!/bin/sh
# tk.sh name... : the functions of each game that use a script name (tokens1_all.txt / tokens2_all.txt)
cd "$(dirname "$0")"
for n in "$@"; do echo "$n | T1: $(awk -F'\t' -v n="$n" 'tolower($1)==tolower(n){print $2}' tokens1_all.txt) | T2: $(awk -F'\t' -v n="$n" 'tolower($1)==tolower(n){print $2}' tokens2_all.txt)"; done
