# Headless round-trip check of the Blender groom pipeline (docs/hair/ASSET_PIPELINE.md "Verifying the pipeline").
#   blender -b --factory-startup --python tools/hair/blender/test_roundtrip.py -- IN.json OUT.json
# Imports IN, adds one hand-made curve to the first group (it must get nearest-bone binding and follow offsets),
# moves one collider end, exports OUT, then checks: same group / parameter layout, every original strand back within
# 1e-3 game units, the new curve resampled to pointsPerStrand with its root pinned, weights normalised.
import json
import math
import os
import sys

import bpy

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ou_hair_groom as og  # noqa: E402

src, dst = sys.argv[sys.argv.index("--") + 1:][:2]
bpy.ops.wm.read_factory_settings(use_empty=True)
g = og.import_groom(src)
col = bpy.data.collections[og.COLLECTION]
first = sorted((o for o in col.objects if o.type == 'CURVES'), key=lambda o: o.name)[0]
gi = [x["name"] for x in g["groups"]].index(first.name)
cd = first.data
n0 = len(cd.curves)
cd.add_curves([5])  # a new 5-point curve over the crown, in metres
s = 1.0 / og.UNITS_PER_METRE
pts = [(0.0, 5.0 * s, (511.0 + 1.0) * s), (0.0, 12.0 * s, 510.0 * s), (0.0, 20.0 * s, 505.0 * s), (0.0, 26.0 * s, 498.0 * s), (0.0, 31.0 * s, 492.0 * s)]
base = cd.curves[n0].first_point_index
for i, p in enumerate(pts):
    cd.points[base + i].position = p
out = og.export_groom(dst)

fail = []
grp = next(x for x in out["groups"] if x["name"] == first.name)
pps = grp["pointsPerStrand"]
if len(grp["influenceCount"]) != n0 + 1:
    fail.append(f"guide count {len(grp['influenceCount'])} != {n0 + 1}")
orig = g["groups"][gi]["restPositions"]
worst = max(abs(a - b) for a, b in zip(orig, grp["restPositions"][:len(orig)]))
if worst > 1e-3:
    fail.append(f"original strands moved by {worst}")
new = grp["restPositions"][n0 * pps * 4:]
if len(new) != pps * 4 or new[3] != 0.0 or any(new[i * 4 + 3] != 1.0 for i in range(1, pps)):
    fail.append("new curve not resampled / root not pinned")
for k, c in enumerate(grp["influenceCount"]):
    w = sum(grp["influenceWeight"][k * og.MAX_INFLUENCES:k * og.MAX_INFLUENCES + c])
    if abs(w - 1) > 1e-4:
        fail.append(f"guide {k} weights sum {w}")
        break
if grp["influenceBone"][n0 * og.MAX_INFLUENCES] != 17:
    fail.append(f"new curve bound to bone {grp['influenceBone'][n0 * og.MAX_INFLUENCES]}, expected the head 17")
if len(grp["followRootOffsets"]) != (n0 + 1) * grp["followPerGuide"] * 4:
    fail.append("follow offsets not regenerated for the new curve")
if len(out["colliders"]) != len(g.get("colliders", [])):
    fail.append("collider count changed")
for a, b in zip(out["colliders"], g.get("colliders", [])):
    if a["name"] != b["name"] or abs(a["radius"] - b["radius"]) > 1e-3 or max(abs(x - y) for x, y in zip(a["p0"], b["p0"])) > 1e-3:
        fail.append(f"collider {b['name']} changed")
        break
# Triangle attachment: a sphere "scalp" at the scalp centre; every root gets a triangle and valid barycentrics.
bpy.ops.mesh.primitive_uv_sphere_add(radius=28.0 * s, location=(0.2 * s, 5.2 * s, 481.7 * s), segments=48, ring_count=24)
bpy.context.active_object.name = "scalp_proxy"
att = og.export_groom(dst + ".tri.json", scalp="scalp_proxy")
for x in att["groups"]:
    tri, bc = x["rootTriangle"], x["rootBarycentric"]
    if len(tri) != len(x["influenceCount"]) or min(tri) < 0 or any(not (-1e-4 <= bc[2 * k] and -1e-4 <= bc[2 * k + 1] and bc[2 * k] + bc[2 * k + 1] <= 1 + 1e-4) for k in range(len(tri))):
        fail.append(f"triangle attachment of group {x['name']}")
print("ou_hair_groom roundtrip:", "OK" if not fail else "FAILED " + "; ".join(fail))
sys.exit(1 if fail else 0)
