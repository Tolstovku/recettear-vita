@echo off
rem Installs what is missing (it asks first) and builds everything: build.bat "C:\path\to\Recettear"
rem With a double click it asks for the folder. build.bat -Help shows all options.
setlocal
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" %*
set "RESULT=%ERRORLEVEL%"
if "%~1"=="" pause
exit /b %RESULT%
