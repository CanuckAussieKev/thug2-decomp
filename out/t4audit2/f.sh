#!/bin/sh
# f.sh 4|2 <function address> - every instruction of one function of a dump
D=/c/Dev/scratch-t4audit-ghidra/t$1.dump
awk -v f="$2" '/^F /{p=($2==f)} p&&/^I /{print substr($0,3)}' "$D" | cut -c1-140
