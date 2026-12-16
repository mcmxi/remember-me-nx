#!/usr/bin/env python3
"""Replace the icon in an NRO's asset section, leaving code, NACP and RomFS unchanged.

Usage: python tools/nro_set_icon.py IN.nro ICON.jpg OUT.nro

The NRO header stores the code image size at 0x18. The asset section follows it:
'ASET', version, then (offset, size) u64 pairs for the icon, NACP and RomFS, with
offsets relative to the start of the asset header. This is the layout libnx's
nro.h describes and devkitPro's elf2nro writes.
"""
import struct
import sys


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    src, icon_path, dst = sys.argv[1:]
    data = open(src, 'rb').read()
    if data[0x10:0x14] != b'NRO0':
        sys.exit('not an NRO (no NRO0 magic at 0x10)')
    nro_size = struct.unpack_from('<I', data, 0x18)[0]
    aset = data[nro_size:]
    if aset[:4] != b'ASET':
        sys.exit('no ASET section after the code image')
    version = struct.unpack_from('<I', aset, 4)[0]
    sections = [struct.unpack_from('<QQ', aset, 8 + 16 * i) for i in range(3)]
    blobs = [aset[off:off + size] if size else b'' for off, size in sections]
    icon = open(icon_path, 'rb').read()
    if icon[:2] != b'\xff\xd8':
        sys.exit('icon is not a JPEG')
    blobs[0] = icon
    header_size = 8 + 16 * 3
    out_sections, pos = [], header_size
    for blob in blobs:
        out_sections.append((pos if blob else 0, len(blob)))
        pos += len(blob)
    header = b'ASET' + struct.pack('<I', version)
    for off, size in out_sections:
        header += struct.pack('<QQ', off, size)
    with open(dst, 'wb') as f:
        f.write(data[:nro_size])
        f.write(header)
        for blob in blobs:
            f.write(blob)
    print(f'icon {sections[0][1]} -> {len(icon)} bytes; nacp {sections[1][1]}, romfs {sections[2][1]} kept; '
          f'code image {nro_size} bytes unchanged')


if __name__ == '__main__':
    main()
