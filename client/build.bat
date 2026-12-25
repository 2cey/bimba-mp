@echo off
REM Build bimba-multiplayer.exe (launcher) + bimba_engine.dll (injected engine).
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
rc /nologo /fo "%OUT%\pulp_engine.res" "%ROOT%engine\pulp_engine.rc"
if errorlevel 1 exit /b 1

echo === compiling engine DLL ===
py -3.12 "%ROOT%..\keep.py" "%OUT%\bimba_engine.dll" "%ROOT%engine" "%ROOT%common" "%~f0"
if not errorlevel 1 goto engine_done
cl /nologo /O2 /W3 /LD "%ROOT%engine\pulp_engine.c" "%OUT%\pulp_engine.res" /Fe:"%OUT%\bimba_engine.dll" /Fo:"%OUT%\\" winhttp.lib
if errorlevel 1 exit /b 1
py -3.12 "%ROOT%..\keep.py" --save "%OUT%\bimba_engine.dll" "%ROOT%engine" "%ROOT%common" "%~f0"
:engine_done

echo === compiling launcher resource ===
rc /nologo /fo "%OUT%\pulp.res" "%ROOT%launcher\pulp.rc"
if errorlevel 1 exit /b 1

echo === compiling launcher exe ===
py -3.12 "%ROOT%..\keep.py" "%OUT%\bimba-multiplayer.exe" "%ROOT%launcher" "%ROOT%common" "%~f0"
if not errorlevel 1 goto launcher_done
cl /nologo /O2 /W3 "%ROOT%launcher\pulp.c" "%ROOT%launcher\host.c" "%OUT%\pulp.res" /Fe:"%OUT%\bimba-multiplayer.exe" /Fo:"%OUT%\\" /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED user32.lib
if errorlevel 1 exit /b 1
py -3.12 "%ROOT%..\keep.py" --save "%OUT%\bimba-multiplayer.exe" "%ROOT%launcher" "%ROOT%common" "%~f0"
:launcher_done

echo === done ===
dir /b "%OUT%"
endlocal
