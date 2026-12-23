#!/bin/sh
# a.sh <dump> <from> <to> - instructions in an address range (hex, lower case, 8 digits)
awk -v a="$2" -v b="$3" '/^I /{ if ($2>=a && $2<=b) print substr($0,3) }' "$1" | cut -c1-150
