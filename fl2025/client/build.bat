@echo off
REM Build flim.exe (launcher) + flim_engine.dll (injected engine).
REM Requires MSVC Build Tools. Output goes to client\native\out\.
setlocal

set VCVARS="C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist %VCVARS% set VCVARS="C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist %VCVARS% (
  echo vcvars64.bat not found - adjust VCVARS in build.bat
  exit /b 1
)
call %VCVARS% >nul

set ROOT=%~dp0
set OUT=%ROOT%out
if not exist "%OUT%" mkdir "%OUT%"

echo === compiling engine resource ===
rc /nologo /fo "%OUT%\flim_engine.res" "%ROOT%engine\flim_engine.rc"
if errorlevel 1 exit /b 1

echo === compiling engine DLL ===
py -3.12 "%ROOT%..\..\keep.py" "%OUT%\bimba_engine.dll" "%ROOT%engine" "%ROOT%common" "%ROOT%launcher\flim.ico" "%ROOT%..\..\client\engine\pl_drawn.h" "%~f0"
if not errorlevel 1 goto engine_done
cl /nologo /O2 /W3 /LD "%ROOT%engine\flim_engine.c" "%OUT%\flim_engine.res" /Fe:"%OUT%\bimba_engine.dll" /Fo:"%OUT%\\" winhttp.lib /link /RELEASE
if errorlevel 1 exit /b 1
py -3.12 "%ROOT%..\..\keep.py" --save "%OUT%\bimba_engine.dll" "%ROOT%engine" "%ROOT%common" "%ROOT%launcher\flim.ico" "%ROOT%..\..\client\engine\pl_drawn.h" "%~f0"
:engine_done

echo === update signing key ===
cl /nologo /O2 /W3 "%ROOT%dev\sign.c" /Fe:"%OUT%\sign.exe" /Fo:"%OUT%\\"
if errorlevel 1 exit /b 1
"%OUT%\sign.exe" key "%ROOT%..\update-signing.key" "%ROOT%launcher\update_key.h"
if errorlevel 1 exit /b 1

echo === compiling launcher resource ===
set DANCER=
if exist "%ROOT%launcher\mascot.png" set DANCER=/d HAVE_DANCER
rc /nologo %DANCER% /fo "%OUT%\flim.res" "%ROOT%launcher\flim.rc"
if errorlevel 1 exit /b 1

echo === compiling launcher exe ===
REM these settings are the ones Microsoft's scanner passed: check with vt_scan.py after changing them
py -3.12 "%ROOT%..\..\keep.py" "%OUT%\bimba-multiplayer.exe" "%ROOT%launcher" "%ROOT%common" "%ROOT%..\..\art\bimba.png" "%~f0"
if not errorlevel 1 goto launcher_done
cl /nologo /O1 /GL /W3 /EHsc "%ROOT%launcher\flim.c" "%ROOT%launcher\ui.cpp" "%OUT%\flim.res" /Fe:"%OUT%\bimba-multiplayer.exe" /Fo:"%OUT%\\" /link /LTCG /OPT:REF /OPT:ICF /RELEASE /SUBSYSTEM:WINDOWS /MANIFEST:EMBED user32.lib gdi32.lib
if errorlevel 1 exit /b 1
py -3.12 "%ROOT%..\..\keep.py" --save "%OUT%\bimba-multiplayer.exe" "%ROOT%launcher" "%ROOT%common" "%ROOT%..\..\art\bimba.png" "%~f0"
:launcher_done

echo === compiling installer ===
cl /nologo /O2 /W3 "%ROOT%launcher\setup.c" "%OUT%\flim.res" /Fe:"%OUT%\setup_stub.exe" /Fo:"%OUT%\\" /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED
if errorlevel 1 exit /b 1

echo === done ===
dir /b "%OUT%"
endlocal
