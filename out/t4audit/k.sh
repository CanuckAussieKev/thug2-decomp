#!/bin/sh
# k.sh 4|2 addr...  - constants
cd /c/Dev/scratch-t4audit-ghidra
if [ "$1" = 4 ]; then P=THPS4; X=THPS4.exe; else P=THUG2PM_ghidra_mcp; X=THUG2PM.exe; fi
shift
cmd //c "C:\ghidra\support\analyzeHeadless.bat C:\Dev\scratch-t4audit-ghidra $P -process $X -readOnly -noanalysis -scriptPath C:\Dev\scratch-t4audit-ghidra\scripts -postScript K.java $*" 2>&1 | grep "K.java> K" | sed 's/INFO  K.java> //; s/ (GhidraScript).*//'
