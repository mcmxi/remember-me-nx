#!/usr/bin/env python3
"""remember-me-nx gate 7 (2026-12-09): per thread, the share of its busy samples spent in the PowerPC register
save / restore helpers (__savegprlr_N, __restgprlr_N, __savefpr_N, __restfpr_N, __savevmx_N, __restvmx_N) and in the
game's memcpy (sub_82F6A6F0), from a rex_profile.log window. The helpers are what the codegen's register diet
(non_volatile_as_local, references/asura-nx/app/renut_config.toml:26) removes; compare this number before and after.

Uses tools/profile_breakdown.py's parsing and tools/switch_hot_functions.py's map reader (the same window rules):

  python tools/profile_helper_share.py PROFILE --map app/out/switch-renut/renut.map --from-report N --to-report M

The map must be the one of the exact NRO that wrote the profile.
"""
import argparse
import collections
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import profile_breakdown as pb  # noqa: E402
import switch_hot_functions as shf  # noqa: E402

HELPER = re.compile(r'__(save|rest)(gpr|fpr|vmx|gprlr)')
MEMCPY = 'sub_82F6A6F0'


def main():
    a = argparse.ArgumentParser()
    a.add_argument('profile')
    a.add_argument('--map', required=True)
    a.add_argument('--from-report', type=int, default=0)
    a.add_argument('--to-report', type=int, default=10 ** 9)
    a.add_argument('--min-cpu', type=float, default=5.0)
    args = a.parse_args()
    sections = shf.load_map(args.map)
    starts = [s[0] for s in sections]

    def name_of(off):
        i = shf.bisect.bisect_right(starts, off) - 1
        if i >= 0 and sections[i][0] <= off < sections[i][1]:
            return sections[i][2].replace('__imp__', '')
        return '?'

    reports, cur, thread = [], None, None
    for line in open(args.profile, encoding='utf-8', errors='replace'):
        m = pb.REPORT.match(line)
        if m:
            cur = {'fps': float(m.group(2)), 'threads': {}}
            reports.append(cur)
            thread = None
            continue
        m = pb.THREAD.match(line)
        if m and cur is not None:
            thread = cur['threads'].setdefault((m.group(1), m.group(2)), {'cpu': float(m.group(3)),
                                                                          'pcs': collections.Counter()})
            continue
        m = pb.PC.match(line)
        if m and thread is not None:
            thread['pcs'][int(m.group(1), 16)] += int(m.group(2))
    window = [r for i, r in enumerate(reports) if args.from_report <= i <= args.to_report]
    if not window:
        sys.exit('no reports in that window (%d reports in the file)' % len(reports))
    n = len(window)
    print('reports %d-%d of %d, game %.1f fps on average' % (args.from_report, args.from_report + n - 1, len(reports),
                                                             sum(r['fps'] for r in window) / n))
    agg = {}
    for r in window:
        for key, t in r['threads'].items():
            g = agg.setdefault(key, {'cpu': 0.0, 'pcs': collections.Counter()})
            g['cpu'] += t['cpu'] / n
            g['pcs'].update(t['pcs'])
    print('%-22s %6s %7s %9s %8s' % ('thread', 'CPU', 'busy', 'helpers', 'memcpy'))
    for (tid, name), g in sorted(agg.items(), key=lambda kv: -kv[1]['cpu']):
        if g['cpu'] < args.min_cpu:
            continue
        busy = sum(g['pcs'].values())
        helpers = memcpy = 0
        for pc, c in g['pcs'].items():
            fn = name_of(pc)
            if HELPER.search(fn):
                helpers += c
            elif fn == MEMCPY:
                memcpy += c
        pct = (lambda x: 100.0 * x / busy) if busy else (lambda x: 0.0)
        print('%-22s %5.1f%% %7d %8.1f%% %7.1f%%' % (name[:22], g['cpu'], busy, pct(helpers), pct(memcpy)))


if __name__ == '__main__':
    main()
