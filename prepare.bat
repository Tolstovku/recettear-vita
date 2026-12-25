@echo off
rem Makes the game data for the Vita from your own copy of Recettear. Builds nothing.
rem With a double click it asks for the folder. prepare.bat -Help shows all options.
setlocal
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" -DataOnly %*
set "RESULT=%ERRORLEVEL%"
if "%~1"=="" pause
exit /b %RESULT%
