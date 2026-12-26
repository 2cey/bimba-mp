@echo off
REM Builds the plugin tester for vst_scan.py into vst_out (64-bit and 32-bit).
cd /d "%~dp0"
if not exist vst_out mkdir vst_out
cd vst_out
set VS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
if not exist "%VS%\VC\Auxiliary\Build\vcvars64.bat" set VS=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools
setlocal
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
cl /nologo /W3 /O2 /EHsc /Fe:probe64.exe ..\vst_probe.cpp user32.lib ole32.lib advapi32.lib
if errorlevel 1 exit /b 1
endlocal
call "%VS%\VC\Auxiliary\Build\vcvars32.bat" >nul
cl /nologo /W3 /O2 /EHsc /Fe:probe32.exe ..\vst_probe.cpp user32.lib ole32.lib advapi32.lib
