@echo off
setlocal
rem app_cpp\build.cmd - build the KARDS tracker with MSVC
rem (same toolchain family as the original: MSVC 14.44; this machine has 14.51)
cd /d "%~dp0"

set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" goto :novcvars
call "%VCVARS%" >nul
if errorlevel 1 goto :fail

if not exist card_titles.inc python gen_data_inc.py
if errorlevel 1 goto :fail
if not exist card_details.inc python gen_data_inc.py
if errorlevel 1 goto :fail
if not exist bin mkdir bin

rem /MT = static CRT (same as original), /utf-8 for the embedded Chinese table,
rem /std:c++17 for inline constexpr data (generated card_titles.inc)
cl /nologo /EHsc /O2 /MT /std:c++17 /utf-8 /DUNICODE /D_UNICODE main.cpp /link /subsystem:windows /entry:wmainCRTStartup user32.lib gdi32.lib gdiplus.lib comctl32.lib shell32.lib bcrypt.lib dwmapi.lib /out:bin\KardsReplica.exe
if errorlevel 1 goto :fail

echo built: %~dp0bin\KardsReplica.exe
exit /b 0

:novcvars
echo [error] MSVC vcvars64 not found: %VCVARS%
exit /b 1

:fail
echo [error] build failed
exit /b 1
