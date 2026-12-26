@echo off
cd /d "%~dp0"
set VCVARS="C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist %VCVARS% set VCVARS="C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
call %VCVARS% >nul
cl /nologo /W3 t_samples.c /Fe:t_samples.exe winhttp.lib shell32.lib user32.lib gdi32.lib bcrypt.lib advapi32.lib
cl /nologo /W3 t_build.c /Fe:t_build.exe winhttp.lib shell32.lib user32.lib gdi32.lib bcrypt.lib advapi32.lib
cl /nologo /W3 t_ui.c /Fe:t_ui.exe winhttp.lib shell32.lib user32.lib gdi32.lib bcrypt.lib advapi32.lib
cl /nologo /W3 t_invite.c /Fe:t_invite.exe user32.lib
cl /nologo /W3 t_flfind.c /Fe:t_flfind.exe user32.lib
cl /nologo /W3 t_report.c /Fe:t_report.exe user32.lib
rem needs the internet: t_takeover.exe ..\..\out\Bimba-Multiplayer\
cl /nologo /W3 t_takeover.c /Fe:t_takeover.exe winhttp.lib ws2_32.lib shell32.lib user32.lib gdi32.lib bcrypt.lib advapi32.lib ole32.lib

cl /nologo /W3 t_update.c /Fe:t_update.exe
set DANCER=
if exist ..\..\launcher\mascot.png set DANCER=/d HAVE_DANCER
rc /nologo %DANCER% /fo flim.res ..\..\launcher\flim.rc
cl /nologo /W3 /EHsc t_window.c ..\..\launcher\ui.cpp flim.res /Fe:t_window.exe user32.lib
rc /nologo /fo skin.res ..\..\engine\flim_engine.rc
cl /nologo /W3 t_skin.c skin.res /Fe:t_skin.exe /link /MANIFEST:EMBED
