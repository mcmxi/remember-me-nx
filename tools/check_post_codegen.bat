@echo off
rem 2026-12-14: guard against unoptimised NROs. The build runs the code generator again when its inputs change
rem ("Codegen summary: N written", N > 0), and that rewrites app\generated WITHOUT post_codegen.py's passes (the
rem CMake hook for it is off). From 01:15 to 08:38 on 2026-12-14 every NRO was built that way and nobody noticed.
rem Called at the end of build_switch.bat and build_pc.bat: fails when a regenerated file lacks the passes' marks.
rem Fix when it fails: python tools\post_codegen.py, move the PCH .gch aside, build again.
setlocal
set "GEN=%~dp0..\app\generated"
if not exist "%GEN%\renut_recomp.0.cpp" exit /b 0
findstr /m /c:"REX_INL(" "%GEN%\renut_recomp.0.cpp" >nul && findstr /m /c:"REX_FNEG_FUSED" "%GEN%\renut_pch.h" >nul && exit /b 0
echo.
echo check_post_codegen: FAILED. app\generated has no post_codegen marks: the build re-ran the code generator.
echo   This NRO is UNOPTIMISED. Run: python tools\post_codegen.py, move the PCH .gch aside, then build again.
exit /b 2
