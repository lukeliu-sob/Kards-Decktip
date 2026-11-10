@echo off
rem start.cmd - launch the KARDS tracker (builds with MSVC on first run)
rem (kept ASCII-only: cmd.exe parses .cmd files in the OEM codepage)
rem usage:
rem   start.cmd          run app_cpp\bin\KardsReplica.exe
rem   start.cmd --demo   preview the UI with synthetic data
if not exist "%~dp0app_cpp\bin\KardsReplica.exe" (
    echo [build] compiling with MSVC ...
    cmd /c "%~dp0app_cpp\build.cmd" || (pause & exit /b 1)
)
start "" "%~dp0app_cpp\bin\KardsReplica.exe" %*
exit /b 0
