#!/bin/sh
# w.sh <dump> <pattern> - instructions matching, with their function
awk -v p="$2" '/^F /{f=$2; next} $0 ~ p {print f, $0}' "$1" | cut -c1-170
