@echo off
setlocal
rem app_cpp\build.cmd - build the KARDS tracker (CMake + Ninja + MSVC)
rem (kept ASCII-only: cmd.exe parses .cmd files in the OEM codepage)
rem usage:
rem   build.cmd            release build  -> app_cpp\bin\KardsReplica.exe
rem   build.cmd debug      debug build    -> app_cpp\bin\KardsReplica_d.exe (+ .pdb)
rem   build.cmd test       release build, then run --filter-selftest via ctest
rem   build.cmd package    release build + test, then zip -> dist\<name>V<ver>.zip
rem CMakeLists.txt / CMakePresets.json live in the repository root.
cd /d "%~dp0.."

set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "PRESET=release"
if /i "%MODE%"=="debug" set "PRESET=debug"
if /i not "%MODE%"=="release" if /i not "%MODE%"=="debug" if /i not "%MODE%"=="test" if /i not "%MODE%"=="package" goto :usage

rem ---- locate MSVC (any VS 2022+ edition with the C++ x64 tools) via vswhere
rem      skipped when already inside a developer prompt
if defined VCToolsInstallDir goto :havevc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :novs
set "VSDIR="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto :novs
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto :fail
:havevc
where cmake >nul 2>nul || goto :nocmake
where ninja >nul 2>nul || goto :nocmake

cmake --preset %PRESET% || goto :fail
cmake --build --preset %PRESET% || goto :fail
if /i "%MODE%"=="test" goto :test
if /i "%MODE%"=="package" goto :test
goto :done

:test
ctest --preset %PRESET% || goto :fail
if /i not "%MODE%"=="package" goto :done
cpack --preset %PRESET% || goto :fail

:done
echo [ok] %MODE% done
exit /b 0

:usage
echo usage: build.cmd [release^|debug^|test^|package]
exit /b 2

:novs
echo [error] MSVC x64 tools not found (install VS Build Tools with "Desktop development with C++")
exit /b 1

:nocmake
echo [error] cmake/ninja not on PATH (add the "C++ CMake tools for Windows" component)
exit /b 1

:fail
echo [error] %MODE% failed
exit /b 1
