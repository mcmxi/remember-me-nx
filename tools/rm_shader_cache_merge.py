#!/usr/bin/env python3
"""Remember Me: puts a partial translation into the finished shader cache (a full one takes over an hour).

    python tools/rm_shader_cache_merge.py <part.cpp> <full.cpp> <out.cpp>

Each is XenosRecomp's SPIR-V-only cache with its <name>.spirv.zst next to it. Every shader of <part> must be in <full>
with the same table entry apart from its SPIR-V (masks, constants, flags, vertex inputs and literals): anything else stops
the merge. The shaders not in <part> keep their bytes. Game data: the build tree only, never committed.
"""
import os
import re
import sys
from compression import zstd


def block(text, name):
    m = re.search(name + r'\[\]\s*=\s*\{\n(.*?)\n\};', text, re.S)
    return m.start(1), m.end(1), m.group(1).split('\n')


def load(path):
    text = open(path, encoding='utf-8').read()
    if 'g_compressedDxilCache' in text or 'g_shaderCacheLayout = 7;' not in text:
        sys.exit(f'rm_shader_cache_merge: {path} is not a SPIR-V-only cache of layout 7')
    blob = zstd.decompress(open(path + '.spirv.zst', 'rb').read())
    rows = [[int(v, 0) for v in re.findall(r'0x[0-9A-Fa-f]+|\d+', r)] for r in block(text, 'ShaderCacheEntry g_shaderCacheEntries')[2]]
    if any(len(r) != 29 for r in rows):
        sys.exit(f'rm_shader_cache_merge: {path}: not 29 numbers an entry')
    return text, blob, rows, block(text, 'ShaderVertexInput g_shaderVertexInputs')[2], block(text, 'ShaderLiteral g_shaderLiterals')[2]


def meta(cache, r):
    """An entry without its offsets: the masks, constants and flags, its vertex inputs and its literals."""
    return r[5:24], r[28], cache[3][r[24]:r[24] + r[25]], cache[4][r[26]:r[26] + r[27]]


def main():
    part, full, out = sys.argv[1:4]
    p, f = load(part), load(full)
    new = {r[0]: r for r in p[2]}
    missing = set(new) - {r[0] for r in f[2]}
    if missing:
        sys.exit(f'rm_shader_cache_merge: {len(missing)} shaders are not in {full}')
    text = f[0]
    start, end, lines = block(text, 'ShaderCacheEntry g_shaderCacheEntries')
    blob, replaced = bytearray(), 0
    for i, r in enumerate(f[2]):
        data = f[1][r[3]:r[3] + r[4]]
        if r[0] in new:
            q = new[r[0]]
            if meta(p, q) != meta(f, r):
                sys.exit(f'rm_shader_cache_merge: {r[0]:016X}: more than the SPIR-V differs')
            data = p[1][q[3]:q[3] + q[4]]
            replaced += 1
        head = re.match(r'(\s*\{ 0x[0-9A-F]+, \d+, \d+, )\d+, \d+(, .*)$', lines[i])
        lines[i] = f'{head.group(1)}{len(blob)}, {len(data)}{head.group(2)}'
        blob += data
    text = text[:start] + '\n'.join(lines) + text[end:]
    packed = zstd.compress(bytes(blob), level=19)
    old, path = (os.path.abspath(x).replace('\\', '/') + '.spirv.zst' for x in (full, out))
    if f'#embed "{old}"'.lower() not in text.lower():
        sys.exit(f'rm_shader_cache_merge: no #embed of {old}')
    text = re.sub(r'#embed "[^"]*"', lambda m: f'#embed "{path}"', text)
    text = re.sub(r'(g_spirvCacheCompressedSize = )\d+', rf'\g<1>{len(packed)}', text)
    text = re.sub(r'(g_spirvCacheDecompressedSize = )\d+', rf'\g<1>{len(blob)}', text)
    open(path + '.tmp', 'wb').write(packed)
    open(out + '.tmp', 'w', encoding='utf-8', newline='\n').write(text)
    os.replace(path + '.tmp', path)
    os.replace(out + '.tmp', out)
    print(f'rm_shader_cache_merge: {replaced} of {len(f[2])} shaders replaced, SPIR-V {len(f[1])} -> {len(blob)} bytes, '
          f'packed {len(packed)}')


if __name__ == '__main__':
    main()
