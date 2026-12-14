#!/usr/bin/env python3
"""Find the guest setjmp / longjmp by shape (base-port-notes.md:78, asura-nx): setjmp stores f14-f31 and r13-r31
into the buffer at r3, longjmp loads them back from it. Lists both and every direct caller.
    python tools/find_setjmp.py [app/generated]"""
import glob
import os
import re
import sys

gen = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'app', 'generated')
FUNC = re.compile(r'^DEFINE_REX_FUNC\((sub_[0-9A-F]{8})\)')
STORE = re.compile(r'^\s*// (stfd f(1[4-9]|2\d|3[01])|stw r(1[3-9]|2\d|3[01])),-?\d+\(r3\)')
LOAD = re.compile(r'^\s*// (lfd f(1[4-9]|2\d|3[01])|lwz r(1[3-9]|2\d|3[01])),-?\d+\(r3\)')
found = {}
bodies = {}
for path in sorted(glob.glob(os.path.join(gen, 'renut_recomp.*.cpp'))):
    name = None
    for line in open(path, encoding='utf-8', errors='replace'):
        m = FUNC.match(line)
        if m:
            name = m.group(1)
            found[name] = [0, 0, os.path.basename(path)]
            continue
        if name:
            if STORE.match(line):
                found[name][0] += 1
            elif LOAD.match(line):
                found[name][1] += 1
sj = [n for n, v in found.items() if v[0] >= 30]
lj = [n for n, v in found.items() if v[1] >= 30]
print('setjmp-like (>= 30 stores of f14-f31 / r13-r31 at r3):', ', '.join('%s %s' % (n, found[n]) for n in sj) or 'none')
print('longjmp-like (>= 30 loads):', ', '.join('%s %s' % (n, found[n]) for n in lj) or 'none')
targets = set(sj + lj)
if targets:
    callers = {t: set() for t in targets}
    for path in sorted(glob.glob(os.path.join(gen, 'renut_recomp.*.cpp'))):
        name = None
        for line in open(path, encoding='utf-8', errors='replace'):
            m = FUNC.match(line)
            if m:
                name = m.group(1)
                continue
            for t in targets:
                if name and name != t and t + '(ctx' in line:
                    callers[t].add(name)
    for t in sorted(targets):
        print('%s called by %d: %s' % (t, len(callers[t]), ' '.join(sorted(callers[t]))))
