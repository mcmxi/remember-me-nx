@echo off
rem Remember Me NX: builds the Switch files from your own copy of the game. Double-click this file.
rem Options: /check  /noshadercache  /anyxex  /nopause   (tools\easy_build\easy_build.py)
setlocal
cd /d "%~dp0"
set "PY="
py -3 -c "import sys" >nul 2>nul && set "PY=py -3"
if not defined PY python -c "import sys" >nul 2>nul && set "PY=python"
if not defined PY goto nopython
%PY% tools\easy_build\easy_build.py %*
set "CODE=%ERRORLEVEL%"
goto end

:nopython
echo.
echo Python is not installed.
echo Get Python 3 from https://www.python.org/downloads/
echo Tick "Add python.exe to PATH" in its installer, then run BUILD.bat again.
set "CODE=1"

:end
echo.
echo %* | findstr /i "nopause" >nul || pause
exit /b %CODE%
