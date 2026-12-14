#!/usr/bin/env python3
"""Remember Me save tools: parse the UE3 tagged-property save stream (PC little-endian / 360 big-endian),
dump it, and convert a PC (Steam) save to the 360 layout.

  python rm_save.py dump  <file> [--be]            parse + print the property tree (PC LE by default)
  python rm_save.py convert <pc_file> <out_file>   PC (LE, 12-byte header) -> 360 (BE, no header)
  python rm_save.py set <360_file> Name=Value ...  edit top-level Int/Str properties of a 360 file (BE)

Layout (found by inspection, 2026-12-05):
  PC : [4 hash][8 const key 55 7B AF CD 35 12 DD AA] version(i32=18) year month day secs  <props...>
  360: version(i32=18) year month day secs <props...>          (all big-endian)
  props: name(str) ; if name=="None" -> end ; type(str) ; size(i32) ; arrayidx(i32) ; payload(size bytes ...)
  str  : i32 len (incl. NUL; negative = UTF-16 chars), bytes.
"""
import re, struct, sys

TRACE = '--trace' in sys.argv
# UE3 native (binary) structs: 4-byte words (floats/ints) swap with the file's endianness; Color is 4 plain bytes.
NATIVE = {'Vector', 'Rotator', 'Quat', 'Plane', 'Guid', 'LinearColor', 'Vector2D', 'Vector4', 'Color', 'Matrix',
          'Box', 'Cylinder', 'IntPoint', 'Sphere', 'Vector2d'}

def swap_native(sname, data):
    if sname == 'Color': return data
    n = len(data) // 4 * 4
    out = bytearray()
    for i in range(0, n, 4): out += data[i:i+4][::-1]
    return bytes(out) + data[n:]

class R:
    def __init__(s, b, be): s.b, s.o, s.be = b, 0, be
    def i32(s):
        v = struct.unpack_from('>i' if s.be else '<i', s.b, s.o)[0]; s.o += 4; return v
    def raw(s, n):
        v = s.b[s.o:s.o+n]; s.o += n; return v
    def str(s):
        n = s.i32()
        if n == 0: return ''
        if n < 0:
            n = -n; v = s.raw(n*2); return v[:-2].decode('utf-16-be' if s.be else 'utf-16-le')
        v = s.raw(n); return v[:-1].decode('latin-1')

class W:
    def __init__(s, be): s.b, s.be = bytearray(), be
    def i32(s, v): s.b += struct.pack('>i' if s.be else '<i', v)
    def raw(s, v): s.b += v
    def str(s, v):
        if v == '': s.i32(0); return
        try: d = v.encode('latin-1'); s.i32(len(d)+1); s.b += d + b'\0'
        except UnicodeEncodeError:
            d = v.encode('utf-16-be' if s.be else 'utf-16-le'); s.i32(-(len(d)//2+1)); s.b += d + b'\0\0'

def parse_props(r, end=None):
    """-> list of (name, type, arrayidx, value). value: int/float/str/bytes/list/dict as appropriate."""
    out = []
    while True:
        if end is not None and r.o >= end:
            return out
        name = r.str()
        if name == '':
            raise ValueError('empty property name (an int 0 read as a record)')
        if name == 'None':
            out.append(('None', None, 0, None)); return out
        typ = r.str(); size = r.i32(); idx = r.i32()
        start = r.o
        if TRACE: print(f'@{start:6d} {name}: {typ} size={size} idx={idx}', file=sys.stderr)
        if typ == 'StructProperty':
            sname = r.str(); start = r.o
            if sname in NATIVE:   # binary struct: raw words, no property list
                val = ('native', sname, r.raw(size), r.be)
            else:
                val = ('struct', sname, parse_props(r, start + size))
        elif typ == 'IntProperty': val = r.i32()
        elif typ == 'FloatProperty':
            val = struct.unpack_from('>f' if r.be else '<f', r.b, r.o)[0]; r.o += 4
        elif typ == 'StrProperty': val = r.str()
        elif typ == 'NameProperty': val = ('name', r.str())
        elif typ == 'BoolProperty': val = ('bool', r.raw(1))   # size field is 0, one value byte follows
        elif typ == 'ByteProperty':
            en = r.str(); start = r.o   # size excludes the enum name
            val = ('byte', en, r.str() if en != 'None' else r.raw(1))
        elif typ == 'ArrayProperty':
            val = parse_array(r, start, size, r.be)
        else:
            val = ('raw', typ, r.raw(size))
        if typ != 'BoolProperty' and r.o - start != size:
            raise ValueError(f'size mismatch in {name}:{typ} at {start}: read {r.o-start}, header {size}')
        out.append((name, typ, idx, val))

def parse_array(r, start, size, be):
    """Array element type is not stored. Try each layout; keep the first that consumes exactly `size` bytes:
    records (property lists), ints, strings, else raw 4-byte words."""
    n = r.i32(); end = start + size; first = r.o
    def attempt(fn):
        r.o = first
        try:
            items = fn()
            return items if r.o == end else None
        except Exception:
            return None
    items = attempt(lambda: [('props', parse_props(r)) for _ in range(n)])
    if items is not None and not (n and all(p[1] == [('None', None, 0, None)] for p in items) and end - first != 4 * n):
        return ('array', n, items)
    if end - first == 4 * n:
        r.o = first; return ('array', n, [('int', r.i32()) for _ in range(n)])
    def strs():
        out = []
        for _ in range(n):
            l = struct.unpack_from('>i' if be else '<i', r.b, r.o)[0]
            if abs(l) > 4096: raise ValueError('implausible string')
            out.append(('str', r.str()))
        return out
    items = attempt(strs)
    if items is not None: return ('array', n, items)
    print(f'WARNING: array at {start} (n={n}) not understood; copied as raw words (may be wrong)', file=sys.stderr)
    r.o = first; raw = r.raw(end - first)
    return ('array', n, [('raw', raw, be)])

def write_props(w, props):
    for name, typ, idx, val in props:
        w.str(name)
        if name == 'None': return
        w.str(typ)
        body = W(w.be)
        if typ == 'StructProperty':
            if val[0] == 'native': body.raw(swap_native(val[1], val[2]) if val[3] != w.be else val[2])
            else: write_props(body, val[2])
        elif typ == 'IntProperty': body.i32(val)
        elif typ == 'FloatProperty': body.raw(struct.pack('>f' if w.be else '<f', val))
        elif typ == 'StrProperty': body.str(val)
        elif typ == 'NameProperty': body.str(val[1])
        elif typ == 'BoolProperty': body.raw(val[1])
        elif typ == 'ByteProperty':
            (body.str(val[2]) if val[1] != 'None' else body.raw(val[2]))
        elif typ == 'ArrayProperty':
            body.i32(val[1])
            for kind, *rest in val[2]:
                if kind == 'props': write_props(body, rest[0])
                elif kind == 'int': body.i32(rest[0])
                elif kind == 'str': body.str(rest[0])
                else:   # raw words, swap if endianness differs
                    data, src_be = rest
                    body.raw(swap_native('Raw', data) if src_be != w.be else data)
        else: body.raw(val[2])
        w.i32(0 if typ == 'BoolProperty' else len(body.b)); w.i32(idx)   # bool: size 0, value byte still follows
        if typ in ('StructProperty', 'ByteProperty'): w.str(val[1])   # type/enum name sits outside the counted size
        w.raw(bytes(body.b))

def write_head(w, head):
    if len(head) == 2:
        for v in head: w.i32(v)
        return
    for v in head[:5]: w.i32(v)
    w.str(head[5])
    for v in head[6:]: w.i32(v)

def show(props, ind=0):
    for name, typ, idx, val in props:
        pad = '  '*ind
        if name == 'None': continue
        if name == '__tail__':
            for kind, items in val: print(f'{pad}[trailer {kind} x{len(items)}] {items[:4]}{" ..." if len(items) > 4 else ""}')
            continue
        if typ == 'StructProperty' and val[0] == 'native': print(f'{pad}{name}: native {val[1]} {val[2].hex()}')
        elif typ == 'StructProperty': print(f'{pad}{name}: struct {val[1]}'); show(val[2], ind+1)
        elif typ == 'ArrayProperty':
            print(f'{pad}{name}: array[{val[1]}]')
            for k, *item in val[2][:6]:
                if k == 'props': print(f'{pad}  - {{'); show(item[0], ind+2); print(f'{pad}  }}')
                elif k == 'raw': print(f'{pad}  - raw {len(item[0])} bytes')
                else: print(f'{pad}  - {item[0]}')
            if val[1] > 6: print(f'{pad}  ... {val[1]-6} more')
        else: print(f'{pad}{name}: {typ} = {val if not isinstance(val, tuple) else val[1:]}')

def load(path, be, pc_header):
    b = open(path, 'rb').read()
    r = R(b, be)
    if pc_header: r.o = 12
    if 'options' in path.lower():
        head = [r.i32(), r.i32()]                                  # version, data version
    else:
        head = [r.i32() for _ in range(5)]                         # version, year, month, day, secs
        head.append(r.str()); head += [r.i32() for _ in range(5)]  # level name + 5 ints (preamble)
    props = parse_props(r)
    if r.o < len(b):   # options trailer: count-prefixed int / string arrays until end of file
        tail = []
        while r.o < len(b):
            n = r.i32(); first = r.o
            is_str = False
            if n > 0 and r.o + 4 <= len(b):
                L = struct.unpack_from('>i' if be else '<i', b, r.o)[0]
                if 1 < L < 256 and r.o + 4 + L <= len(b):
                    body = b[r.o+4:r.o+4+L]
                    is_str = body[-1] == 0 and all(32 <= c < 127 for c in body[:-1])
            if not is_str and not re.search(rb'[A-Za-z_]{4,}', b[first-4:]):
                # nothing but numbers left: every remaining 4-byte word just swaps; array boundaries don't matter
                rest = b[first-4:]
                words = [struct.unpack_from('>i' if be else '<i', rest, k)[0] for k in range(0, len(rest) // 4 * 4, 4)]
                tail.append(('words', words)); r.o = first - 4 + len(words) * 4
                if len(rest) % 4: tail.append(('bytes', rest[len(words)*4:])); r.o = len(b)
                break
            if TRACE: print(f'trailer @{first-4} count={n} {"strs" if is_str else "ints"}', file=sys.stderr)
            if is_str: tail.append(('strs', [r.str() for _ in range(n)]))
            else: tail.append(('ints', [r.i32() for _ in range(n)]))
        props.append(('__tail__', None, 0, tail))
    return head, props, r, len(b)

def write_all(w, head, props):
    write_head(w, head)
    write_props(w, [p for p in props if p[0] != '__tail__'])
    for p in props:
        if p[0] == '__tail__':
            for kind, items in p[3]:
                if kind == 'bytes': w.raw(items); continue
                if kind != 'words': w.i32(len(items))
                for v in items: (w.str(v) if kind == 'strs' else w.i32(v))

def main():
    a = sys.argv[1:]
    if not a: sys.exit(__doc__)
    if a[0] == 'dump':
        be = '--be' in a
        head, props, r, n = load(a[1], be, not be)
        print('header(version,year,month,day,secs):', head); show(props)
        print(f'consumed {r.o} of {n} bytes' + ('' if r.o == n else '  <-- TRAILING DATA'))
    elif a[0] == 'roundtrip':   # PC -> parse -> write PC layout again; must equal the original bytes after the 12-byte prefix
        head, props, r, n = load(a[1], False, True)
        w = W(False); write_all(w, head, props)
        orig = open(a[1], 'rb').read()[12:]
        same = bytes(w.b) == orig
        open(a[1] + '.rt', 'wb').write(open(a[1], 'rb').read()[:12] + bytes(w.b))
        print(f'roundtrip {a[1]}: wrote {len(w.b)} bytes, original {len(orig)} -> {"IDENTICAL" if same else "DIFFERENT"}')
        if not same:
            for i, (x, y) in enumerate(zip(w.b, orig)):
                if x != y: print(f'first difference at body offset {i} (file offset {i+12}): wrote {x:02X}, original {y:02X}'); break
    elif a[0] == 'convert':
        head, props, r, n = load(a[1], False, True)
        if r.o != n: print(f'warning: {n-r.o} trailing bytes ignored')
        w = W(True)
        write_all(w, head, props)
        open(a[2], 'wb').write(bytes(w.b)); print('wrote', a[2], len(w.b), 'bytes')
    elif a[0] == 'set':
        head, props, r, n = load(a[1], True, False)
        for kv in a[3:] if False else a[2:]:
            k, v = kv.split('=', 1)
            for i, (name, typ, idx, val) in enumerate(props):
                if name == k:
                    props[i] = (name, typ, idx, int(v) if typ == 'IntProperty' else v); print('set', k, v)
        w = W(True)
        write_all(w, head, props); open(a[1], 'wb').write(bytes(w.b))

main()




