@echo off
rem remember-me-nx (gate 7, speed): the PGO-OPTIMISED Switch NRO. Step 3 of 3 (see build_switch_pgogen.bat). Run it only after
rem  python tools\pgo_merge.py <folder with the .stream> pgo-inplace   has filled pgo-inplace\ (the configure stops without a profile).
rem Output: app\out\switch-pgouse\renut.nro. A NEW folder each time: ninja does not track the .gcda files, so a folder built with an
rem older profile would not rebuild (app\CMakeLists.txt:374-375). Same tree as the instrumented build.
rem Not tools\build_switch_release.bat: that one builds with BANJO_RENUT_RELEASE_SHADERS=ON (a deko3d_glsl.bin beside the NRO);
rem remember-me-nx keeps its shaders inside the NRO, like app\out\switch-lto (Gears did the same: gears-notes.md:750-751).
rem REF: Gears-NX\docs\gears-notes.md:749-751 (-DBANJO_PGO=use -DBANJO_SWITCH_LTO=ON, app/out/switch-pgouse),
rem      asura-nx\docs\building.md:123-129, tools\build_switch_release.bat (structure).
setlocal
set "BUILD_DIR=%~dp0..\app\out\switch-pgouse"
if "%RENUT%"=="" set "RENUT=ON"
if "%LTO_JOBS%"=="" set "LTO_JOBS=12"
set "CMAKE_EXTRA=-DBLUR_CARD_VIEWS_ONLY=OFF -DBANJO_PGO=use -DBANJO_SWITCH_LTO=ON -DBANJO_SWITCH_LTO_JOBS=%LTO_JOBS%"
call "%~dp0build_switch.bat" %*
