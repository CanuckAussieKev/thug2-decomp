#!/bin/sh
# dec.sh 4|2 addr... | @file  - decompiles into c4/ or c2/
cd /c/Dev/scratch-t4audit-ghidra
if [ "$1" = 4 ]; then P=THPS4; X=THPS4.exe; else P=THUG2PM_ghidra_mcp; X=THUG2PM.exe; fi
n=$1; shift
cmd //c "C:\ghidra\support\analyzeHeadless.bat C:\Dev\scratch-t4audit-ghidra $P -process $X -readOnly -noanalysis -scriptPath C:\Dev\scratch-t4audit-ghidra\scripts -postScript DecF.java C:\Dev\scratch-t4audit-ghidra\c$n $*" 2>&1 | grep -E "NOFUNC|ERROR|Exception"
