#!/usr/bin/env python3
"""Remember Me: the PC build's shader cache from tools/switch_shaders.ps1's translation, without a second one.

switch_shaders.ps1's XenosRecomp (built without DXIL) already wrote the cache of every shader with its SPIR-V
(out/deko3d_shaders/shader_cache_deko3d.cpp). The PC build's own step translates all 21,593 again, for DXIL too (hours).
The PC runs Vulkan only: this copies that cache to app/out/pc/renut_gpu/shader_cache.cpp, with empty DXIL symbols as
tools/renut_switch_shader_cache.py writes them (the D3D12 back end has no shaders in such a build), and the build takes
it with -DRM_PC_SHADER_CACHE_CPP (app/cmake/banjo_renut_gpu.cmake). Game data: never committed.
"""
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'out', 'deko3d_shaders', 'shader_cache_deko3d.cpp')
OUT_DIR = os.path.join(ROOT, 'app', 'out', 'pc', 'renut_gpu')


def main():
    text = open(SRC, encoding='utf-8').read()
    mark = 'const uint8_t g_compressedSpirvCache[]'
    if mark not in text or 'g_compressedDxilCache' in text:
        sys.exit(f'rm_pc_shader_cache: {SRC} is not a SPIR-V-only cache')
    os.makedirs(OUT_DIR, exist_ok=True)
    blob = os.path.join(OUT_DIR, 'shader_cache.cpp.spirv.zst')
    shutil.copyfile(SRC + '.spirv.zst', blob)
    old = (SRC + '.spirv.zst').replace('\\', '/')
    if old not in text:
        sys.exit(f'rm_pc_shader_cache: no #embed of {old}')
    text = text.replace(old, blob.replace('\\', '/'))
    text = text.replace(mark, 'const uint8_t g_compressedDxilCache[] = {0};\n'
                              'const size_t g_dxilCacheCompressedSize = 0;\n'
                              'const size_t g_dxilCacheDecompressedSize = 0;\n' + mark)
    out = os.path.join(OUT_DIR, 'shader_cache.cpp')
    open(out, 'w', encoding='utf-8', newline='\n').write(text)
    print(f'rm_pc_shader_cache: {out} ({os.path.getsize(blob)} bytes of SPIR-V)')


if __name__ == '__main__':
    main()
