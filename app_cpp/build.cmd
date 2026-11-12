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

rem ---- pinned toolchain: read toolchain.ini (repo root; single source, also read by CMake and CI)
rem      MSVC_VER / WINSDK_VER pick the vcvars toolset + SDK, VS_RANGE limits vswhere to VS 2022 17.14
rem      (VS 2026 may be installed side by side and is deliberately not used); CL_VERSION is checked by CMake.
if not exist toolchain.ini goto :noini
for /f "usebackq eol=; tokens=1,* delims==" %%a in ("toolchain.ini") do set "%%a=%%b"
if not defined MSVC_VER goto :noini
if not defined WINSDK_VER goto :noini
if not defined VS_RANGE goto :noini

rem ---- locate VS: KARDS_VSDIR (set by CI after installing the pinned Build Tools) wins; otherwise vswhere.
rem      skipped when already inside a developer prompt with the pinned toolset
rem (%VAR:~0,5% breaks when VAR is undefined, so copy into a never-empty helper first)
set "_VCT=x%VCToolsVersion%"
if "%_VCT:~1,5%"=="%MSVC_VER%" goto :havevc
set "VSDIR="
if defined KARDS_VSDIR set "VSDIR=%KARDS_VSDIR%"
if defined VSDIR goto :callvc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :novs
rem (via a temp file: the ")" in the range and nested quotes break a for /f command line)
set "VSDIR_TMP=%TEMP%\kards_vsdir_%RANDOM%.txt"
"%VSWHERE%" -latest -products * -version "%VS_RANGE%" -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%VSDIR_TMP%"
set /p VSDIR=<"%VSDIR_TMP%"
del "%VSDIR_TMP%" >nul 2>nul
if not defined VSDIR goto :novs
:callvc
echo [vs] %VSDIR%
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" %WINSDK_VER% -vcvars_ver=%MSVC_VER% >nul
if errorlevel 1 goto :novcver
set "_VCT=x%VCToolsVersion%"
if not "%_VCT:~1,5%"=="%MSVC_VER%" goto :novcver
:havevc
echo [toolchain] MSVC %VCToolsVersion% / Windows SDK %WindowsSDKVersion%
where cmake >nul 2>nul || goto :nocmake
where ninja >nul 2>nul || goto :nocmake

rem ---- build from a fixed path: subst the repo root to K:\ for the duration of the build.
rem      MSVC output depends on the source path (its length changes internal symbol order even
rem      with /Brepro), so local, CI and any other checkout must compile from the same path to
rem      get a byte-identical exe. subst needs no admin rights and is removed at the end; a
rem      mapping left by an interrupted run (same target) is reused.
set "ROOT=%CD%"
set "BUILD_DRIVE=K:"
set "SUBST_MADE="
if /i "%ROOT%"=="%BUILD_DRIVE%\" goto :onroot
set "SUBST_TARGET="
for /f "tokens=1,* delims=>" %%a in ('subst ^| findstr /b /i /c:"%BUILD_DRIVE%"') do set "SUBST_TARGET=%%b"
if defined SUBST_TARGET set "SUBST_TARGET=%SUBST_TARGET:~1%"
if defined SUBST_TARGET if /i not "%SUBST_TARGET%"=="%ROOT%" goto :drivebusy
if not defined SUBST_TARGET if exist %BUILD_DRIVE%\ goto :drivebusy
if not defined SUBST_TARGET subst %BUILD_DRIVE% "%ROOT%" || goto :drivebusy
set "SUBST_MADE=1"
cd /d %BUILD_DRIVE%\
:onroot
echo [path] building from %CD% (= %ROOT%)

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
call :unsubst
echo [ok] %MODE% done
exit /b 0

:unsubst
if not defined SUBST_MADE exit /b 0
cd /d "%ROOT%"
subst %BUILD_DRIVE% /D
exit /b 0

:drivebusy
echo [error] %BUILD_DRIVE% is already in use (subst target: "%SUBST_TARGET%"); free it, e.g. subst %BUILD_DRIVE% /D
exit /b 1

:usage
echo usage: build.cmd [release^|debug^|test^|package]
exit /b 2

:noini
echo [error] toolchain.ini missing or incomplete (needs MSVC_VER, WINSDK_VER, VS_RANGE)
exit /b 1

:novs
echo [error] VS 2022 17.14 with MSVC x64 tools not found (install VS 2022 Build Tools: "Desktop development with C++")
exit /b 1

:novcver
echo [error] MSVC %MSVC_VER% or Windows SDK %WINSDK_VER% not installed in "%VSDIR%"
echo         add components: "MSVC v143 - VS 2022 C++ x64/x86 build tools" and "Windows 11 SDK (10.0.26100.0)"
exit /b 1

:nocmake
echo [error] cmake/ninja not on PATH (add the "C++ CMake tools for Windows" component)
exit /b 1

:fail
call :unsubst
echo [error] %MODE% failed
exit /b 1
