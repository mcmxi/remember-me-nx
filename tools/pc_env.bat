@echo off
rem Sets up the Windows host toolchain for building ReXGlue projects on the build PC.
rem The same tools as playbooks\Enter-PortEnv.ps1 (all under I:\x360-ports\toolchain):
rem   - MSVC headers/libs (VS 2022 Build Tools) + Windows SDK 10.0.26100.0
rem   - CMake and Ninja (never the MSYS2 cmake: it mangles Windows paths)
rem   - LLVM clang driving the MSVC ABI (-target x86_64-pc-windows-msvc), linked with lld-link
rem Usage: call tools\pc_env.bat, then run cmake with %REX_CMAKE_COMPILERS%.
set "TOOLCHAIN=I:\x360-ports\toolchain"
set "WINSDK=C:\Program Files (x86)\Windows Kits\10"
set "SDKV=10.0.26100.0"
set "MSVC="
for /d %%v in ("%TOOLCHAIN%\VS2022BT\VC\Tools\MSVC\*") do set "MSVC=%%v"
if not defined MSVC echo pc_env: no MSVC under %TOOLCHAIN%\VS2022BT& exit /b 1
set "INCLUDE=%MSVC%\include;%WINSDK%\Include\%SDKV%\ucrt;%WINSDK%\Include\%SDKV%\um;%WINSDK%\Include\%SDKV%\shared;%WINSDK%\Include\%SDKV%\winrt"
set "LIB=%MSVC%\lib\x64;%WINSDK%\Lib\%SDKV%\ucrt\x64;%WINSDK%\Lib\%SDKV%\um\x64"
set "PATH=%TOOLCHAIN%\LLVM\bin;%TOOLCHAIN%\CMake\bin;%TOOLCHAIN%\Ninja;%TOOLCHAIN%\VulkanSDK\Bin;C:\Program Files\Python314;%PATH%;%WINSDK%\bin\%SDKV%\x64;I:\x360-ports\devkitpro\msys2\usr\bin"
set "LLVM_BIN=I:/x360-ports/toolchain/LLVM/bin"
set "PY_EXE=C:/Program Files/Python314/python.exe"
set REX_CMAKE_COMPILERS=-DCMAKE_C_COMPILER=%LLVM_BIN%/clang.exe -DCMAKE_CXX_COMPILER=%LLVM_BIN%/clang++.exe -DCMAKE_C_COMPILER_TARGET=x86_64-pc-windows-msvc -DCMAKE_CXX_COMPILER_TARGET=x86_64-pc-windows-msvc -DCMAKE_LINKER_TYPE=LLD -DCMAKE_RC_COMPILER=%LLVM_BIN%/llvm-rc.exe -DCMAKE_AR=%LLVM_BIN%/llvm-ar.exe "-DCMAKE_C_FLAGS=-march=x86-64-v2" "-DCMAKE_CXX_FLAGS=-march=x86-64-v2" "-DPYTHON_EXECUTABLE=%PY_EXE%" "-DPython3_EXECUTABLE=%PY_EXE%"
rem The code generator writes the loaded game image here (tools\post_codegen.py: ro_constants.py and the entry modes
rem of flush_mode_flow.py read it). Game data: never committed or distributed.
set "REXGLUE_DUMP_IMAGE=%~dp0..\out\renut_image.bin"
