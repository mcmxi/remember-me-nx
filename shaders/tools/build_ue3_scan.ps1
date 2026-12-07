# remember-me-nx (2026-12-07, gate 4): build ue3_shader_scan into out\tools with the SDK's libmspack. Run with
# toolchain clang on PATH (playbooks\Enter-PortEnv.ps1).
# One change to lzxd.c, made on a copy in out\tools (the SDK's file stays): after an uncompressed LZX block of odd
# length libmspack skips a pad byte (CAB's format); the Xbox 360's XMemCompress writes none, so 21 blocks of Remember
# Me's packages failed with "bad block type" until the skip was removed.
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $root
$m = "sdk/thirdparty/libmspack/cabextract/mspack"
$out = "out/tools"
New-Item -ItemType Directory -Force $out | Out-Null
$src = Get-Content "$m/lzxd.c" -Raw
$new = [regex]::Replace($src, '(\(lzx->block_length & 1\)\)\s*\{\s*READ_IF_NEEDED;\s*)i_ptr\+\+;', '$1/* XMemCompress: no pad byte */')
if ($new -eq $src) { throw "lzxd.c: the pad byte skip was not found" }
Set-Content "$out/lzxd_xmem.c" $new
$ErrorActionPreference = "Continue"
clang -O2 -D_CRT_SECURE_NO_WARNINGS "-I$m" -c "$out/lzxd_xmem.c" -o "$out/lzxd.o"
if ($LASTEXITCODE -ne 0) { throw "lzxd.c failed" }
clang -O2 -D_CRT_SECURE_NO_WARNINGS "-I$m" -c "$m/system.c" -o "$out/system.o"
if ($LASTEXITCODE -ne 0) { throw "system.c failed" }
clang++ -O2 -std=c++17 -D_CRT_SECURE_NO_WARNINGS "-I$m" -Iapp/thirdparty/reblue-XenosRecomp/thirdparty/xxHash `
    shaders/tools/ue3_shader_scan.cpp "$out/lzxd.o" "$out/system.o" -o "$out/ue3_shader_scan.exe"
if ($LASTEXITCODE -ne 0) { throw "ue3_shader_scan.cpp failed" }
"built $out/ue3_shader_scan.exe"
