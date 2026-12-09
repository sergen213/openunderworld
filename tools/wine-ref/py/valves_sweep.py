#!/usr/bin/env python3
"""Reduce the chart_valves21.sh Wine traces (analogue stick sweep on the Realm of the Dead valve wheels) to one row per hold: what each stick angle did.

usage: valves_sweep.py CASE_DIR HOLDS.txt [ours.txt]
  CASE_DIR   chart/valves21 with v21_h<hold>_a<deg>.tsv
  HOLDS.txt  the `SW hold` lines of ClimbTraversalReal.SurveyHoldMoves (ours hold id, root x y z)
  ours.txt   optional: the same output's angle rows; printed beside Wine's, differences marked with *
A cell is the hold she moved to (S592), L for a lean (S575..S578 / S583..S587 with no move), R for a lean that went on by itself onto a ledge (S614), '.' for nothing,
F for a fall. The stick is held ticks 80..130; the case starts with her air-attached to the hold, so the first idle is checked at tick 79.
"""
import csv, glob, os, re, sys

def holds(path):
    out, cur = {}, None
    for l in open(path):
        m = re.match(r'SW hold (\d+) stance (\d+) root (-?\d+) (-?\d+) (-?\d+)', l)
        if m: out[int(m[1])] = tuple(float(m[i]) for i in (3, 4, 5))
    return out

def nearest(h, x, z):
    best = min(h, key=lambda k: (h[k][0] - x) ** 2 + (h[k][2] - z) ** 2)
    return best if (h[best][0] - x) ** 2 + (h[best][2] - z) ** 2 < 40 ** 2 else None

def classify(tsv, h):
    rows = list(csv.reader(open(tsv), delimiter='\t'))[1:]
    st = {int(r[0]): (int(r[1]), float(r[5]), float(r[7])) for r in rows if r[0].lstrip('-').isdigit()}
    start = nearest(h, st[79][1], st[79][2]) if 79 in st else None
    after = [(t, s) for t, s in sorted(st.items()) if t >= 80]
    states = [s[0] for _, s in after]
    if any(s in (1033, 1034, 294, 1280) for s in states): return start, 'F'
    if 592 in states:
        last = max(t for t, s in after if s[0] == 592)
        end = st[min(last + 8, max(st))]
        return start, nearest(h, end[1], end[2]) if nearest(h, end[1], end[2]) is not None else 'M'
    if 614 in states or 539 in states: return start, 'R'
    if any(575 <= s <= 578 or 583 <= s <= 587 for s in states): return start, 'L'
    return start, '.'

if __name__ == '__main__':
    d, hp = sys.argv[1], sys.argv[2]
    h = holds(hp)
    ours = {}
    if len(sys.argv) > 3:
        cur = None
        for l in open(sys.argv[3]):
            m = re.match(r'SW hold (\d+)', l)
            if m: cur = int(m[1])
            elif l.startswith('SW   ') and cur is not None:
                ours[cur] = dict(tuple(c.split(':')) for c in l.split()[1:])
    byhold = {}
    for f in glob.glob(os.path.join(d, 'v21_h*_a*.tsv')):
        m = re.search(r'v21_h(\d+)_a(-?\d+)\.tsv', f)
        byhold.setdefault(int(m[1]), {})[int(m[2])] = f
    for hold in sorted(byhold):
        cells, diff = [], 0
        for a in sorted(byhold[hold]):
            start, res = classify(byhold[hold][a], h)
            o = ours.get(hold, {}).get(str(a % 360))
            mark = ''
            if o is not None:
                o = {'-1': 'R'}.get(o, o)
                if str(res) != o: mark, diff = '*', diff + 1
            cells.append(f'{a % 360}:{res}{mark}' + (f'({o})' if mark else ''))
        print(f'hold {hold} (wine starts on {start}): ' + ' '.join(cells) + (f'   [{diff} differ]' if ours else ''))
