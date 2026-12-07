#!/usr/bin/env python3
"""Remember Me (2026-12-07, gate 3): Renut's Direct3D hooks, written at Asura's Wrath's addresses, at Remember Me's.

Input: hook_map.json of playbooks/tools/d3d_map_from_asura.py (the state tables' 222 functions are exact, the rest
estimates) and VERDICTS below: every other function's address, read and confirmed in Remember Me's generated code.
Writes docs/remember-me-hook-map.json, the table between the markers in docs/remember-me-notes.md, and the addresses
in the sources of FILES. Idempotent: a second run changes nothing.

  python tools/rm_hook_remap.py [--map I:/x360-ports/remember-me/out/d3d_map/hook_map.json]
  python tools/rm_hook_remap.py --check     no file is written; exit 1 on an open row, an address of Asura's left in the
                                            code, a hook that is not at its mapped address or not at a function's start
"""
import argparse
import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D3D = os.path.join(ROOT, 'app', 'src', 'renut_engine', 'gpu', 'd3d')
FILES = sorted(glob.glob(os.path.join(D3D, 'hooks', '*.cpp'))) + [os.path.join(D3D, 'd3d_native_state.cpp')]
NOTES = os.path.join(ROOT, 'docs', 'remember-me-notes.md')
MAP_OUT = os.path.join(ROOT, 'docs', 'remember-me-hook-map.json')
BEGIN, END = '<!-- hook table: tools/rm_hook_remap.py -->', '<!-- end of hook table -->'

# Asura address: (Remember Me address, evidence).
VERDICTS = {
    # resource.obj: one offset (+0x2B9278) for all; sizes to the next function equal Asura's.
    0x82990150: (0x82C493C8, 'switch on Common & 0xF, frees the HiZ owner word 83A6E208; only Release calls it; size 0x2F8 = Asura'),
    0x82990448: (0x82C496C0, 'called by LockSurface as (resource, 14, level, base, mip, address, size, flags, stack+84); size 0x320 = Asura'),
    0x82990768: (0x82C499E0, 'flushes the BaseFlush / MipFlush ranges (+0x14, +0x18), then atomic Common -= 0x100; 46 game callers; size 0x158'),
    0x82990980: (0x82C49BF8, 'calls itself for a parent resource; GetSurfaceLevel calls it on the texture; size 0x78 = Asura'),
    0x829909F8: (0x82C49C70, 'calls itself and Destroy; 94 game callers; size 0x80 = Asura'),
    0x82990A78: (0x82C49CF0, 'returns 16 / 17 / 18 / 19 / 20 (volume, volume, cube, array, line) from the header'),
    0x829910D8: (0x82C4A350, 'stores 2898, 3658, 3654, 3650 (the export fields of d3d_native_state.cpp); size 0x120 = Asura'),
    0x829911F8: (0x82C4A470, 'clears 2898, sets Fence and ReadFence, 3650 -= 1, 3654 = 0'),
    0x829915C0: (0x82C69AA0, "Asura's label is wrong: the function at that place (82C4C840) only writes predication and the clip to the ring. "
                             '82C69AA0 stores every value the hook stores (2FD8, 28BC = 20002000, 29D4 = FF000 ... 2B24 = E)'),
    # state.obj: the state tables' own offset (+0x2BB280).
    0x829916E8: (0x82C4C968, 'stores SurfaceInfo 2880, 29BC and the scissor rect 32FC; SetRenderTarget and SetDepthStencilSurface call it'),
    0x82991778: (0x82C4C9F8, 'five integer arguments; stores nothing in the device, ring only; SetScissorRect calls it'),
    0x82991A60: (0x82C4CCE0, 'device and f1-f6; stores 32E0-32F8 and the register scales 2908-291C'),
    0x82993FD0: (0x82C4F250, 'stores 32FC-3308 and 28C4 / 28C8; reads ScissorTestEnable 3000'),
    0x829940C8: (0x82C4F348, 'four integers to float and two floats of a D3DVIEWPORT9, then SetViewport 82C4CCE0'),
    0x82994148: (0x82C4F3C8, 'stores the stride / 4 at 3268, compares it with the declaration strides 2FE8'),
    0x82994268: (0x82C4F4E8, 'stores 320C'),
    0x829942F8: (0x82C4F578, 'stores Color0Info 2884 and ColorMask 28DC; InitializePresentationParameters passes (device, 0, surface)'),
    0x82994688: (0x82C4F908, 'stores 3220, 2888, 2940, 2934'),
    0x82994960: (0x82C4FBE0, 'InitializePresentationParameters calls it with the 256-entry ramp; stores 5F30, 42DC'),
    0x82994A30: (0x82C4FCB0, 'InitializePresentationParameters calls it with the 128-segment ramp; stores 5F30, 42DC'),
    # texture.obj: another place in our library than in Asura's (+0x2B5CE0, before state.obj).
    0x82994B58: (0x82C4A838, "the tool's 82C4FDD8 was wrong (a helper of 82C4FF48); (format, &width, &height), called by every layout function; size 0x98 = Asura"),
    0x82994C78: (0x82C4A958, 'seven arguments, calls BlockSizeOfGpuFormat; FindTextureSize calls it; size 0x120 = Asura'),
    0x82994D98: (0x82C4AA78, '14 arguments of which the 10th is not read, as the hook says; format table 82268B08; size 0x380 = Asura'),
    0x829951B0: (0x82C4AE90, '(fetch constant, &width, &height, &depth); size 0xA0 = Asura'),
    0x829953A8: (0x82C4B088, 'seven arguments; Get2DSurfaceDesc and Get3DSurfaceDesc call it; size 0x3D0 = Asura'),
    0x82995778: (0x82C4B458, 'Surface_GetDesc calls it as (parent texture, level, desc); size 0x100 = Asura'),
    0x82995878: (0x82C4B558, 'Volume_GetDesc (82C4C668) calls it and then sets type 16; size 0x100 = Asura'),
    0x82995978: (0x82C4B658, 'eleven arguments (stack 84, 92, 100) in the order LockSurface passes them; size 0x480 = Asura'),
    0x82995DF8: (0x82C4BAD8, 'SubresourceLayout, then LockResource; all eight arguments land where the hook has them; size 0xC0 = Asura'),
    0x82995EB8: (0x82C4BB98, 'LockSurface, then pitch and address + rect offset into D3DLOCKED_RECT; size 0x90 = Asura'),
    0x82995F48: (0x82C4BC28, 'CreateTexture passes its 14 arguments in the order of the hook (stack 84-124); size 0x2F8 = Asura'),
    0x82996240: (0x82C4BF20, 'CreateSurface passes (width, height, format, msaa, parameters, surface, &edram, &hiz)'),
    0x82996590: (0x82C4C268, "the tool's 82C51738 was wrong; (texture, level): allocates a 48-byte surface, stores the parent at +0x18, AddRef on it"),
    0x82996668: (0x82C4C348, 'allocates a 52-byte header, SetTextureHeader, then the base and mip memory; type in r10, pool (r9) not read; size 0x120 = Asura'),
    0x82996788: (0x82C4C468, 'allocates a 48-byte header, SetSurfaceHeader, then EDRAM; size 0x168 = Asura'),
    0x829968F0: (0x82C4C5D0, '(surface, desc): format +0x28, size +0x24, msaa +0x18, or the parent texture level'),
    0x829969D0: (0x82C4C6B0, 'indexes 3278 + 4 * sampler and fetch constant 480 + 24 * sampler; merges 3044 / 305E; r6 = the pending mask'),
    0x82996C20: (0x82C51428, "Asura's label is wrong: the function at that place (82C514E8) takes a segment list, not the device. "
                             '82C51428 is (device, count): m_pRing + 4 * count against m_pRingLimit, KickOff, returns m_pRing'),
    # ring.obj and draw.obj (+0x2BA8C8).
    0x82996F28: (0x82C517F0, '(device, flags, &size, alignment); ring fields 3BD0-3BE4; AllocateInlineData calls it with flags 1'),
    0x82997158: (0x82C51A20, '(device, dwords, alignment): dwords * 4, then RingBufferDeviceAllocate; null while Flags1 & 0x20'),
    0x82998140: (0x82C52A08, '60 callers in the library, all "m_pRing > m_pRingGuarantee"; returns m_pRing'),
    0x82998240: (0x82C52B08, 'compares the fence with 2B1C and *2B10, kicks unless InKickOff 3520 or r6'),
    0x82998650: (0x82C52F18, 'cache flush packet, then BlockOnFence(device, FenceTag, 4, 0)'),
    0x829986D0: (0x82C52F98, '(fence): the device from VdGlobalDevice, then BlockOnFence'),
    0x82998738: (0x82C53000, '(fence): the device from VdGlobalDevice, 2B1C against *2B10, returns 0 / 1'),
    0x829987C8: (0x82C53090, 'the only caller of VdInitializeRingBuffer'),
    0x82998BC0: (0x82C53488, '(device, primitive, count, stride); stores 3614 = kDeviceOffsetVerticesRingEnd'),
    0x82999080: (0x82C53948, 'r6 * r9 = vertex bytes, r8 & 4 = 32-bit indices, r7 index count, r10 and stack 84 the two outputs: as the raw hook'),
    0x829995C0: (0x82C53E88, '(device, primitive, start, count)'),
    0x829999D8: (0x82C542A0, '(device, primitive, start, count); the only draw that reads the index buffer 320C'),
    0x82999E50: (0x82C54718, '(device, primitive, start, count); sets the tessellation mode 2974 and the per-primitive words 2988-29A0'),
    0x8299B330: (0x82C55BF8, 'the only caller of VdSwap; stores 4248, 2B30, 3BF0'),
    # shader.obj and after (+0x2BA848).
    0x8299DE78: (0x82C586C0, '(shader, declaration, strides, pixel shader): declaration +0x1C max stream, strides / 4 to bytes, r6 + 0x40'),
    0x8299E1D8: (0x82C58A20, 'SetShaderGPRAllocation ends in it'),
    0x8299E558: (0x82C58DA0, 'writes exactly what the hook writes: 7, 1, FFFF0000, physical at +0x18'),
    0x8299E590: (0x82C58DD8, 'stores 330C'),
    0x8299E750: (0x82C58F98, 'clears 0x368 bytes; 6, 1, FFFF0000, physical at +0x20; container at +0x368'),
    0x8299E848: (0x82C59090, 'stores 3310'),
    0x8299EA18: (0x82C59260, '(elements, declaration): counts 12-byte elements to stream 0xFF, copies them to +0x34'),
    0x8299EB08: (0x82C59350, '0, 0 becomes 64, 64; flag 1; stores 2B28 with the bit fields of the hook'),
    0x8299F0B8: (0x82C59900, 'one argument; allocates 0x6080, flags 0C000001 at 5F48, device pointer to 83A6D774'),
    0x8299F1A0: (0x82C599E8, "CreateDevice's failure path calls it; releases the device block"),
    0x8299F228: (0x82C59A70, 'one event packet, then Flags1 &= 0xFB, as native::InvalidateConstants'),
    0x8299FAE8: (0x82C5A330, '(query, data): query type at +4, fence at +0x18 against 2B10 / 2B1C, D3DERR 8876086A when not issued'),
    0x8299FE48: (0x82C5A690, 'inserts the mode into 2B24 at bit 12, 2 bits, as the hook'),
    0x829A2D08: (0x82C5D5C8, "the tool's 82C5D560 is D3DDevice_Clear, which converts the colour and calls this one; 22 game callers; "
                             'default rect from the bound surface; Z read only with flag 0x10'),
    0x829A3420: (0x82C503B8, "the tool's 82C5DCC0 is the data cache flush (and 82C5E6A0 stores no copy register); this one stores RB_COPY_* 2A18-2A2C, "
                             '1052 instructions; the game calls it right before Swap with the front buffer'),
    0x829AAF80: (0x82C64230, "the tool's 82C65800 was wrong; stores the default declaration 3118-3160 as the hook; walks both state tables"),
    0x829AB260: (0x82C64510, 'VdQueryVideoMode, front / back / depth surfaces at 3B80 / 3B84 / 3B7C, 0x7C bytes to 367C'),
}

# Functions the hook files name without hooking them, data, and addresses only comments name.
OTHER = {
    0x829909A0: (0x82C49C18, 'CBlocker_Check, unhooked', 'not a function: inside AddRef, as in Asura'),
    0x829913F8: (0x82C4A670, 'D3D_ResetAllState, unhooked', 'not a function: inside EndExport, as in Asura'),
    0x82996948: (0x82C4C628, 'D3DSurface_LockRect, unhooked', 'not a function: inside GetDesc, as in Asura'),
    0x82996580: (0x82C4C190, 'D3DBaseTexture_GetLevelCount, unhooked', 'four instructions, reads the texture header only'),
    0x82994D10: (0x82C4A8D0, 'GetMaxMipLevels, unhooked', 'arithmetic only'),
    0x82995118: (0x82C4ADF8, 'GetTextureDimensions, unhooked', 'reads the texture header only'),
    0x82995250: (0x82C4AF30, 'GetMipTailLevelOffsetCoords, unhooked', 'arithmetic only'),
    0x82B6A310: (0x82F7C180, 'GetCurrentThreadId', 'lwz r11,256(r13); lwz r3,332(r11); blr'),
    0x82B73D00: (0x82F859B8, 'XMemFree', '(address, attributes): bit 31 to MmFreePhysicalMemory'),
    0x83283A70: (0x83A6D774, "the game's device pointer", 'CreateDevice stores it; the game loads r3 from it for every call'),
    0x83212C38: (0x839FAA20, 'global qword copied to device + 2B00', 'CreateDevice'),
    0x820009EC: (0x820009F0, 'import slot of VdGlobalDevice', 'IsFencePending, process type other than 2'),
    0x821C29A8: (0x82268B88, 'the full D3DVIEWPORT9', 'the data is 0, 0, FFFF, FFFF, 0.0, 1.0; format table + 0x80 as in Asura'),
    0x821C2928: (0x82268B08, 'the GPU format table', 'indexed by format * 2 in six texture functions; 3020 at format 6'),
    0x832269D4: (0x83A10698, 'XPhysicalAlloc drops large pages', '82F7C978 clears 0x20000000 while it is set'),
    0x83284518: (0x83A6E208, 'HiZ owner word', 'CreateSurface sets it, Destroy clears it'),
    0x831FE158: (0x839E8248, 'render state table', 'InitializeApiState; state 10 at 839E82C0'),
    0x831FE1D0: (0x839E82C0, 'render state table, state 10', 'found by its 90 setter spacings'),
    0x831FE618: (0x839E8708, 'sampler state table', 'InitializeApiState; found by its 19 setter spacings'),
    0x83297914: (0x83A83D14, 'skip the export NaN vertex', '82C49E70, which BeginExport calls for the first export'),
    0x83297918: (0x83A83D18, 'skip the export 512 pixels', '82C49FC8, which EndExport calls for the last export'),
    0x829A8FC0: (0x82C62270, 'SetScalerParameters, comment only', '14 words to 3730, Flags2 |= 0x10'),
    0x829ABA98: (0x82C64D48, 'InitializeHardwareDevice, comment only', 'CreateDevice calls it'),
}

# A hook this port changed because its arguments differ from Asura's.
RENAMED = {0x829A3420: 'RememberMe_D3DDevice_Resolve_hook', 0x8299B330: 'RememberMe_D3DDevice_Swap_hook'}
ADDRESS = re.compile(r'(sub_|0x)([0-9A-Fa-f]{8})(?![0-9A-Fa-f])')
HOOK = re.compile(r'^BANJO_RENUT_HOOK(_RAW)?(?:_SHARED)?\(sub_([0-9A-F]{8})(?:,\s*([\w:<>]+))?\)')


def build_rows(path):
    rows, open_rows = [], []
    for r in json.load(open(path)):
        ref = int(r['asura'], 16)
        name = RENAMED.get(ref, r['name'])
        if r['cls'] == 'TABLE':
            rows.append(dict(asura=ref, rm=int(r['rm'], 16), name=name, tool='TABLE', verdict='exact',
                             evidence="in the game's own state table"))
        elif ref in VERDICTS:
            rm, evidence = VERDICTS[ref]
            verdict = 'found' if not r['rm'] else 'confirmed' if int(r['rm'], 16) == rm else 'corrected'
            rows.append(dict(asura=ref, rm=rm, name=name, tool=r['cls'], verdict=verdict, evidence=evidence))
        else:
            open_rows.append(r)
    return sorted(rows, key=lambda r: r['asura']), open_rows


def rewrite(text, table):
    def one(m):
        new = table.get(int(m[2], 16))
        return m[0] if new is None else '%s%08X' % (m[1], new)
    return ADDRESS.sub(one, text)


def function_starts():
    rx = re.compile(r'DEFINE_REX_FUNC\((?:__imp__)?sub_([0-9A-F]{8})\)')
    found = set()
    for path in glob.glob(os.path.join(ROOT, 'app', 'generated', '*_recomp.*.cpp')):
        with open(path, encoding='utf-8', errors='replace') as f:
            found.update(int(a, 16) for a in rx.findall(f.read()))
    return found


def check(rows, open_rows, table):
    bad = ['open row: %s %s' % (r['asura'], r['name']) for r in open_rows]
    starts = function_starts()
    want = {r['rm']: r for r in rows}
    if len(want) != len(rows):
        bad.append('two hooks at one address')
    seen = {}
    for path in FILES:
        for n, line in enumerate(open(path, encoding='utf-8', errors='replace'), 1):
            where = '%s:%d' % (os.path.basename(path), n)
            m = HOOK.match(line)
            if m:
                at = int(m[2], 16)
                seen[at] = where
                if at not in want:
                    bad.append('%s: hook at an address that is not in the map: %08X' % (where, at))
                elif m[3] and not want[at]['name'].endswith('>') and m[3] != want[at]['name']:
                    bad.append('%s: %s, the map has %s' % (where, m[3], want[at]['name']))
                if at not in starts:
                    bad.append('%s: %08X is not the start of a generated function' % (where, at))
            for _, a in ADDRESS.findall(line.split('//')[0]):
                a = int(a, 16)
                if a in table or 0x82990000 <= a < 0x829B0000:
                    bad.append("%s: Asura's %08X" % (where, a))
    bad += ['mapped but not hooked: %08X %s' % (a, r['name']) for a, r in want.items() if a not in seen]
    tally = {}
    for r in rows:
        tally[r['tool'] + ' ' + r['verdict']] = tally.get(r['tool'] + ' ' + r['verdict'], 0) + 1
    print('rows by tool class and verdict:', ', '.join('%s %d' % kv for kv in sorted(tally.items())))
    print('open rows: %d | hooks in the sources: %d of %d mapped | generated functions: %d'
          % (len(open_rows), len(seen), len(want), len(starts)))
    for b in bad[:40]:
        print('  BAD', b)
    print('rm_hook_remap --check: %s (%d problems)' % ('FAIL' if bad else 'PASS', len(bad)))
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--map', default='I:/x360-ports/remember-me/out/d3d_map/hook_map.json')
    ap.add_argument('--check', action='store_true')
    args = ap.parse_args()
    rows, open_rows = build_rows(args.map)
    table = {r['asura']: r['rm'] for r in rows}
    table.update({a: v[0] for a, v in OTHER.items()})
    if args.check:
        return check(rows, open_rows, table)
    for path in FILES:
        with open(path, encoding='utf-8', newline='') as f:
            old = f.read()
        new = rewrite(old, table)
        if new != old:
            with open(path, 'w', encoding='utf-8', newline='') as f:
                f.write(new)
            print('rewritten:', os.path.relpath(path, ROOT))
    with open(MAP_OUT, 'w', newline='\n') as f:
        json.dump([dict(r, asura='%08X' % r['asura'], rm='%08X' % r['rm']) for r in rows], f, indent=1)
        f.write('\n')
    lines = [BEGIN, '', '| Name | Remember Me | Asura | Tool class, verdict | Evidence |', '|---|---|---|---|---|']
    for r in rows:
        if r['tool'] != 'TABLE':
            lines.append('| %s | %08X | %08X | %s, %s | %s |'
                         % (r['name'].replace('RAW hook (read its body)', 'raw hook'), r['rm'], r['asura'], r['tool'],
                            r['verdict'], r['evidence']))
    lines += ['', '| Not hooked, or data | Remember Me | Asura | Evidence |', '|---|---|---|---|']
    for a, (rm, name, evidence) in sorted(OTHER.items()):
        lines.append('| %s | %08X | %08X | %s |' % (name, rm, a, evidence))
    lines += ['', END]
    with open(NOTES, encoding='utf-8') as f:
        notes = f.read()
    head, rest = notes.split(BEGIN, 1)
    with open(NOTES, 'w', encoding='utf-8', newline='\n') as f:
        f.write(head + '\n'.join(lines) + rest.split(END, 1)[1])
    return 0


if __name__ == '__main__':
    sys.exit(main())
