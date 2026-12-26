@echo off
rem Makes the game data for the Vita from your own copy of Recettear.
rem With a double click it asks for the folder. prepare.bat -Help shows all options.
setlocal
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\prepare.ps1" %*
set "RESULT=%ERRORLEVEL%"
if "%~1"=="" pause
exit /b %RESULT%
