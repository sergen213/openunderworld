#!/usr/bin/env python3
"""Tick-by-tick table: a Wine chart trace against ours' ClimbTraversalReal.SurveyMovePath output.

usage: climb_path_cmp.py WINE.tsv OURS.txt PRESS_TICK [STEP]
  WINE.tsv   a chart trace (tick state ... px py pz yaw), the stick pressed at PRESS_TICK
  OURS.txt   the `PP tick clip hold H warp W pos x y z yaw a` lines (the probe's tick 0 = the stick press when it was run with t0 = PRESS_TICK too: pass its t0 as OURS_T0)
Prints every STEP-th tick from the press: Wine state / x z, ours clip / hold / x z, and the distance between them.
"""
import csv, math, re, sys
wine = {}
for r in list(csv.reader(open(sys.argv[1]), delimiter='\t'))[1:]:
    if r[0].lstrip('-').isdigit(): wine[int(r[0])] = (int(r[1]), float(r[5]), float(r[6]), float(r[7]), float(r[11]))
ours = {}
for l in open(sys.argv[2]):
    m = re.match(r'PP (\d+) (\S+) hold (-?\d+) warp (\d) pos (\S+) (\S+) (\S+) yaw (\S+)', l)
    if m: ours[int(m[1])] = (m[2], int(m[3]), float(m[5]), float(m[6]), float(m[7]), float(m[8]))
press = int(sys.argv[3]); step = int(sys.argv[4]) if len(sys.argv) > 4 else 4
o0 = int(sys.argv[5]) if len(sys.argv) > 5 else press
print('tick+  wineS   wine x      y        z      yaw  | ours clip              hold  x        y        z      yaw | dxz')
for k in range(-2, 90, step):
    w, o = wine.get(press + k), ours.get(o0 + k)
    if not w or not o: continue
    d = math.hypot(w[1] - o[2], w[3] - o[4])
    print(f'{k:4d}  S{w[0]:<5d} {w[1]:9.1f} {w[2]:8.1f} {w[3]:8.1f} {w[4]:6.1f} | {o[0]:22s} {o[1]:3d} {o[2]:9.1f} {o[3]:8.1f} {o[4]:8.1f} {o[5]:6.1f} | {d:6.1f}')
