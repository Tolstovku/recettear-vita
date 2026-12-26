@echo off
rem For developers: only installs the programs for the build. build.bat does this by itself when something is missing.
setlocal
echo This is for developers. It downloads a compiler and builds the program from the source code.
echo To play, install the finished VPK and use prepare.bat.
echo.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" -Setup %*
set "RESULT=%ERRORLEVEL%"
if "%~1"=="" pause
exit /b %RESULT%
