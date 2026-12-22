@echo off
rem Builds the physrec recorder (32-bit: physrec_inject.exe, physrec_hook.dll, the field lists) into
rem out\physrec\recorder - tools/physrec/README.md.
setlocal
set _MSPDBSRV_ENDPOINT_=physrec32
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d %~dp0..\..
cmake -S tools\physrec\recorder -B out\physrec\recorder -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl.exe || exit /b 1
cmake --build out\physrec\recorder -j 2 || exit /b 1
out\physrec\recorder\physrec_fields_check.exe tools\physrec\recorder\thps3.fields tools\physrec\recorder\thps4.fields tools\physrec\recorder\thug2.fields tools\physrec\recorder\thug1.fields || exit /b 1
