@echo off
rem Builds the host code generator (sdk\out\win-amd64\rexglue.exe), configuring out\host first if needed.
rem Usage: tools\build_host.bat [target]   (default: rexglue)
call "%~dp0pc_env.bat" || exit /b 1
set "TARGET=%~1"
if "%TARGET%"=="" set "TARGET=rexglue"
if not exist "%~dp0..\out\host\build.ninja" call "%~dp0cfg_host.bat" || exit /b 1
cmake --build "%~dp0..\out\host" --target %TARGET% -j 28
