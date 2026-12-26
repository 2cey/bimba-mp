@echo off
cd /d "%~dp0"
set VCVARS="C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist %VCVARS% set VCVARS="C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
call %VCVARS% >nul
cl /nologo /W3 /Zi /fsanitize=address t_fuzz.c /Fe:t_fuzz.exe winhttp.lib shell32.lib user32.lib gdi32.lib bcrypt.lib advapi32.lib
.\t_fuzz.exe %1 %2 %3
