#!/bin/sh
# v.sh <file> [from] [to] - a decompile without its local declarations
awk 'BEGIN{d=0} /^\{$/ && !s {d=1; s=1; print; next} d && /^  $/ {d=0; next} d && /^$/ {d=0; next} !d {print}' "$1" | cut -c1-200 | sed -n "${2:-1},${3:-9999}p"
