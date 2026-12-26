@echo off
rem For developers: installs what is missing (it asks first) and builds everything: build.bat "C:\path\to\Recettear"
rem With a double click it asks for the folder. build.bat -Help shows all options.
setlocal
echo This is for developers. It downloads a compiler and builds the program from the source code.
echo To play, install the finished VPK and use prepare.bat.
echo.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" %*
set "RESULT=%ERRORLEVEL%"
if "%~1"=="" pause
exit /b %RESULT%
