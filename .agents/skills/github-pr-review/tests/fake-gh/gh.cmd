@echo off
rem Test double for the GitHub CLI; see fake-gh.ps1. Put this folder first on PATH.
rem The arguments travel in FAKE_GH_ARGS: "powershell -File" would bind "--input" and "-"
rem as parameter names.
set "FAKE_GH_ARGS=%*"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fake-gh.ps1"
exit /b %ERRORLEVEL%
