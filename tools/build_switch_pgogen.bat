@echo off
rem remember-me-nx (gate 7, speed): the PGO-INSTRUMENTED Switch NRO, in a build folder of its own. Step 1 of 3 (docs/building.md,
rem "The released NRO": 1. instrumented, 2. tools\pgo_merge.py, 3. tools\build_switch_pgouse.bat).
rem Output: app\out\switch-pgogen\renut.nro. It writes pgo\banjo_pgo_<N>.stream next to itself every 2 minutes, at HOME and at exit
rem (app/src/banjo_pgo.cpp). Not for play: slower than the LTO NRO. OFF in every other folder (CMake BANJO_PGO is empty there).
rem REF: Gears-NX\docs\gears-notes.md:746-748 (CMAKE_EXTRA "-DBANJO_PGO=generate -DBANJO_SWITCH_LTO=ON", app/out/switch-pgogen),
rem      asura-nx\docs\building.md:118-119, app\CMakeLists.txt:723-873 (the option itself, already in this tree).
rem The tree must be the one the optimised build will use (same commit, same app\generated, post_codegen done:
rem tools\check_post_codegen.bat): a function that changed between the two builds keeps no profile.
setlocal
set "BUILD_DIR=%~dp0..\app\out\switch-pgogen"
if "%RENUT%"=="" set "RENUT=ON"
if "%LTO_JOBS%"=="" set "LTO_JOBS=12"
rem IN_PLACE unset: a new folder has the copies in place (SASRT_HOT_IN_PLACE ON, as app\out\switch-lto), so the profile is pgo-inplace\.
set "CMAKE_EXTRA=-DBLUR_CARD_VIEWS_ONLY=OFF -DBANJO_PGO=generate -DBANJO_SWITCH_LTO=ON -DBANJO_SWITCH_LTO_JOBS=%LTO_JOBS%"
call "%~dp0build_switch.bat" %*
