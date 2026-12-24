@echo off
cd /d "%~dp0"
set VCVARS="C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist %VCVARS% set VCVARS="C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
call %VCVARS% >nul
cl /nologo /O1 /LD probe.c /Fe:probe.dll user32.lib
