#!/usr/bin/env python3
"""Wine first move per (hold, pad angle) of the l1_ship_sinking_hall valve wall against ours' sweep: valves_first.py TRACE_DIR OURS_SWEEP.txt [holds...].
The first hold (root within 8 of her position) she reaches after tick 79 other than the one she started on, L = a lean state (S575..S578) and no move,
. = nothing; the start hold is checked at tick 79 (cases that did not start on the hold are skipped). A * marks a cell where ours differs."""
import sys, re, glob, os
ROOTS = {3: (-4236, 11059), 6: (-4264, 10391), 12: (-4289, 9562), 11: (-4289, 9404), 13: (-4077, 11059), 14: (-4189, 10676), 15: (-4266, 10805), 16: (-4110, 10933),
         25: (-4289, 9722), 26: (-4106, 10550), 4: (-4325, 9246), 24: (-4480, 9248), 23: (-4636, 9120), 10: (-4636, 8960), 17: (-4669, 8834), 21: (-4824, 8706)}
def near(x, z, tol):
    for h, (rx, rz) in ROOTS.items():
        if (x - rx) ** 2 + (z - rz) ** 2 < tol * tol: return h
trace, ours = sys.argv[1], sys.argv[2]
want = [int(a) for a in sys.argv[3:]]
o = {}
cur = None
for l in open(ours):
    m = re.match(r'SW hold (\d+) ', l)
    if m: cur = int(m.group(1)); continue
    if l.startswith('SW    ') and cur is not None:
        o[cur] = {int(a): r for a, r in (c.split(':') for c in l.split()[1:])}
for H in (want or sorted({int(re.match(r'v21_h(\d+)_', os.path.basename(f)).group(1)) for f in glob.glob(trace + '/v21_h*_a*.tsv')})):
    row = []
    for a in range(0, 360, 15):
        f = '%s/v21_h%d_a%d.tsv' % (trace, H, a)
        if not os.path.exists(f): row.append('%d:?' % a); continue
        rows = []
        for l in open(f).read().splitlines()[1:]:
            c = l.split('\t')
            if c[0].isdigit(): rows.append((int(c[0]), int(c[1]), float(c[5]), float(c[7])))
        s79 = [r for r in rows if r[0] == 79]
        if not s79 or s79[0][1] != 571 or near(s79[0][2], s79[0][3], 40) != H: row.append('%d:x' % a); continue
        res = '.'
        for t, s, x, z in rows:
            if t < 80: continue
            h = near(x, z, 8)
            if h is not None and h != H: res = str(h); break
            if 575 <= s <= 578 and res == '.': res = 'L'
        oursv = o.get(H, {}).get(a, '?')
        mark = '' if (res == oursv or (res in 'L.' and oursv in 'L.' and False)) else '*'
        row.append('%d:%s%s[%s]' % (a, res, mark, oursv))
    print('hold %d wine[ours]: %s' % (H, ' '.join(row)))
