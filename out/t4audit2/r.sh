#!/bin/sh
# r.sh 4|2 <from> <to> - instructions in an address range of a dump (hex; a.sh's awk reads 00505e60 as a number)
D=/c/Dev/scratch-t4audit-ghidra/t$1.dump
awk -v a="x$2" -v b="x$3" '/^I /{ k="x"$2; if (k>=a && k<=b) print substr($0,3) }' "$D" | cut -c1-140
