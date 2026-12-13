# OpenUnderworld hair groom <-> Blender hair curves (docs/hair/ASSET_PIPELINE.md).
#
# Blender add-on (Edit > Preferences > Add-ons > Install from disk) and headless script:
#   blender -b --python tools/hair/blender/ou_hair_groom.py -- import GROOM.json [--save FILE.blend]
#   blender -b FILE.blend --python tools/hair/blender/ou_hair_groom.py -- export OUT.json [--scalp OBJECT] [--candidates 17,16]
#
# Interchange is the ou-hair-groom JSON description (`ou-hair-groom convert x.ouhair x.json` and back). Units: the groom
# is in game units (316.056 per metre, +Z up, the character faces -Y); Blender works in metres with the same axes
# (Blender's front view looks along +Y at a -Y facing character), so the conversion is a uniform scale.
#
# Import: one Curves object per group (collection "ou_groom"); per-curve attributes ou_influence_count,
# ou_bone_<i> / ou_weight_<i> (i < the group's largest influence count); group parameters, follow parameters, the
# skeleton's bone bind positions, colliders and presets as JSON custom properties; colliders also as sphere empties
# (capsules: two empties) so their radius and position can be edited.
# Export: every curve resampled by arc length to the group's pointsPerStrand (root pinned, w = 0); influences from the
# attributes, or nearest-bone binding (candidates, default the head bone 17) for new curves; optional triangle attachment
# to a scalp mesh (closest triangle + barycentrics, mathutils BVH); follow offsets regenerated for curves without them.
bl_info = {
    "name": "OpenUnderworld hair groom",
    "author": "OpenUnderworld",
    "version": (1, 0, 0),
    "blender": (4, 2, 0),
    "location": "File > Import/Export",
    "description": "Import / export OpenUnderworld strand grooms (ou-hair-groom JSON) as hair curves",
    "category": "Import-Export",
}

import json
import math
import sys

import bpy
from mathutils import Vector

UNITS_PER_METRE = 316.056
MAX_INFLUENCES = 16
COLLECTION = "ou_groom"


# ---- deterministic RNG (same splitmix64 as hair::Rng) ------------------------------------------------------------
class Rng:
    MASK = (1 << 64) - 1

    def __init__(self, seed):
        self.s = seed & self.MASK

    def next(self):
        self.s = (self.s + 0x9E3779B97F4A7C15) & self.MASK
        z = self.s
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & self.MASK
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & self.MASK
        return z ^ (z >> 31)

    def uniform(self):
        return (self.next() >> 40) * (1.0 / 16777216.0)


# ---- strand math ----------------------------------------------------------------------------------------------------
def _sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def _add(a, b): return (a[0] + b[0], a[1] + b[1], a[2] + b[2])
def _mul(a, s): return (a[0] * s, a[1] * s, a[2] * s)
def _dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def _len(a): return math.sqrt(_dot(a, a))
def _cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def _norm(a, fb=(0.0, 0.0, 1.0)):
    l = _len(a)
    return _mul(a, 1.0 / l) if l > 1e-9 else fb


def resample(points, n):
    """n points evenly spaced by arc length; first and last kept (hair::resample)."""
    if len(points) < 2:
        return [points[0]] * n
    cum = [0.0]
    for i in range(1, len(points)):
        cum.append(cum[-1] + _len(_sub(points[i], points[i - 1])))
    total, out, seg = cum[-1], [], 1
    for k in range(n):
        d = total * k / (n - 1)
        while seg + 1 < len(points) and cum[seg] < d:
            seg += 1
        span = cum[seg] - cum[seg - 1]
        t = min(max((d - cum[seg - 1]) / span, 0.0), 1.0) if span > 0 else 0.0
        a, b = points[seg - 1], points[seg]
        out.append(_add(a, _mul(_sub(b, a), t)))
    out[-1] = points[-1]
    return out


def closest_on_triangle(p, a, b, c):
    """Closest point and barycentrics (b1, b2) of p on triangle abc (Ericson 5.1.5, as hair::closestOnTriangle)."""
    ab, ac, ap = _sub(b, a), _sub(c, a), _sub(p, a)
    d1, d2 = _dot(ab, ap), _dot(ac, ap)
    if d1 <= 0 and d2 <= 0: return a, (0.0, 0.0)
    bp = _sub(p, b); d3, d4 = _dot(ab, bp), _dot(ac, bp)
    if d3 >= 0 and d4 <= d3: return b, (1.0, 0.0)
    vc = d1 * d4 - d3 * d2
    if vc <= 0 and d1 >= 0 and d3 <= 0:
        v = d1 / (d1 - d3); return _add(a, _mul(ab, v)), (v, 0.0)
    cp = _sub(p, c); d5, d6 = _dot(ab, cp), _dot(ac, cp)
    if d6 >= 0 and d5 <= d6: return c, (0.0, 1.0)
    vb = d5 * d2 - d1 * d6
    if vb <= 0 and d2 >= 0 and d6 <= 0:
        w = d2 / (d2 - d6); return _add(a, _mul(ac, w)), (0.0, w)
    va = d3 * d6 - d5 * d4
    if va <= 0 and (d4 - d3) >= 0 and (d5 - d6) >= 0:
        w = (d4 - d3) / ((d4 - d3) + (d5 - d6)); return _add(b, _mul(_sub(c, b), w)), (1.0 - w, w)
    den = 1.0 / (va + vb + vc); v, w = vb * den, vc * den
    return _add(a, _add(_mul(ab, v), _mul(ac, w))), (v, w)


# ---- import ---------------------------------------------------------------------------------------------------------
def _collection():
    col = bpy.data.collections.get(COLLECTION)
    if col is None:
        col = bpy.data.collections.new(COLLECTION)
        bpy.context.scene.collection.children.link(col)
    return col


def import_groom(path):
    with open(path) as f:
        g = json.load(f)
    if g.get("format") != "ou-hair-groom" or g.get("version") != 1:
        raise ValueError(f"{path}: not an ou-hair-groom version 1 JSON description")
    col = _collection()
    s = 1.0 / UNITS_PER_METRE
    col["ou_groom"] = json.dumps({k: g.get(k) for k in ("name", "skeletonBones", "boneBind", "presets")})
    for gi, gr in enumerate(g["groups"]):
        pps = gr["pointsPerStrand"]
        rp = gr["restPositions"]
        n = len(rp) // (4 * pps)
        cd = bpy.data.hair_curves.new(gr["name"])
        cd.add_curves([pps] * n)
        cd.position_data.foreach_set("vector", [rp[i * 4 + c] * s for i in range(n * pps) for c in range(3)])
        counts = gr["influenceCount"]
        used = max(counts) if counts else 1
        cnt = cd.attributes.new("ou_influence_count", 'INT', 'CURVE')
        cnt.data.foreach_set("value", counts)
        for i in range(used):
            b = cd.attributes.new(f"ou_bone_{i}", 'INT', 'CURVE')
            w = cd.attributes.new(f"ou_weight_{i}", 'FLOAT', 'CURVE')
            b.data.foreach_set("value", [gr["influenceBone"][k * MAX_INFLUENCES + i] for k in range(n)])
            w.data.foreach_set("value", [gr["influenceWeight"][k * MAX_INFLUENCES + i] for k in range(n)])
        ob = bpy.data.objects.new(gr["name"], cd)
        params = {k: v for k, v in gr.items() if k not in ("restPositions", "influenceCount", "influenceBone", "influenceWeight",
                                                          "rootTriangle", "rootBarycentric", "strandUV", "followRootOffsets")}
        fpg = gr.get("followPerGuide", 0)
        offs = gr.get("followRootOffsets", [])
        radius = max((math.sqrt(offs[i] ** 2 + offs[i + 1] ** 2 + offs[i + 2] ** 2) for i in range(0, len(offs), 4)), default=1.0)
        params["followRootRadius"] = radius
        ob["ou_group"] = json.dumps(params)
        ob["ou_follow_offsets"] = json.dumps(offs)   # reused on export while the curve count is unchanged
        ob["ou_guides"] = n
        ob["ou_group_index"] = gi   # group order = collider groupMask bits
        col.objects.link(ob)
    for i, c in enumerate(g.get("colliders", [])):
        ends = [("p0", c["bone"])] + ([("p1", c["bone1"])] if c["kind"] == "capsule" else [])
        for key, bone in ends:
            e = bpy.data.objects.new(f"collider_{i:02d}_{c['name']}_{key}", None)
            e.empty_display_type = 'SPHERE'
            e.empty_display_size = c["radius"] * s
            e.location = [v * s for v in c[key]]
            e["ou_collider"] = json.dumps({k: v for k, v in c.items() if k not in ("p0", "p1")})
            e["ou_collider_index"], e["ou_collider_end"], e["ou_bone"] = i, key, bone
            col.objects.link(e)
    return g


# ---- export ---------------------------------------------------------------------------------------------------------
def _scalp_triangles(name):
    ob = bpy.data.objects.get(name)
    if ob is None or ob.type != 'MESH':
        raise ValueError(f"scalp object {name!r} is not a mesh")
    me = ob.evaluated_get(bpy.context.evaluated_depsgraph_get()).to_mesh()
    me.calc_loop_triangles()
    mw = ob.matrix_world
    verts = [tuple(v * UNITS_PER_METRE for v in (mw @ v.co)) for v in me.vertices]
    tris = [tuple(t.vertices) for t in me.loop_triangles]
    from mathutils.bvhtree import BVHTree
    return verts, tris, BVHTree.FromPolygons([Vector(v) for v in verts], tris)  # loop-triangle indices = rootTriangle


def export_groom(path, scalp=None, candidates=None):
    col = bpy.data.collections.get(COLLECTION)
    if col is None:
        raise ValueError(f"no '{COLLECTION}' collection (import a groom first)")
    bpy.context.view_layer.update()   # matrix_world is stale in background mode until the depsgraph runs
    meta = json.loads(col.get("ou_groom", "{}"))
    bone_bind = meta.get("boneBind") or []
    bone_bind = [tuple(bone_bind[i:i + 3]) for i in range(0, len(bone_bind), 3)]
    candidates = candidates or ([17] if len(bone_bind) > 17 else list(range(len(bone_bind))))
    scalp_mesh = _scalp_triangles(scalp) if scalp else None
    out = {"format": "ou-hair-groom", "version": 1, "name": meta.get("name") or "blender", "skeletonBones": meta.get("skeletonBones") or 0,
           "boneBind": [c for b in bone_bind for c in b], "groups": [], "colliders": [], "presets": meta.get("presets") or []}
    groups = sorted((o for o in col.objects if o.type == 'CURVES' and "ou_group" in o), key=lambda o: (o.get("ou_group_index", 1 << 30), o.name))
    for ob in groups:
        params = json.loads(ob["ou_group"])
        pps = params["pointsPerStrand"]
        cd, mw = ob.data, ob.matrix_world
        flat = [0.0] * (len(cd.points) * 3)
        cd.position_data.foreach_get("vector", flat)
        attr = cd.attributes
        used = 0
        while f"ou_bone_{used}" in attr and used < MAX_INFLUENCES:
            used += 1
        rest, icount, ibone, iweight, rtri, rbary = [], [], [], [], [], []
        for k, curve in enumerate(cd.curves):
            pts = [tuple(c * UNITS_PER_METRE for c in (mw @ Vector(flat[3 * i:3 * i + 3])))
                   for i in range(curve.first_point_index, curve.first_point_index + curve.points_length)]
            if len(pts) < 2:
                continue
            if len(pts) != pps:   # untouched or edited-in-place curves keep their points; others are resampled by arc length
                pts = resample(pts, pps)
            for j, p in enumerate(pts):
                rest += [p[0], p[1], p[2], 0.0 if j == 0 else 1.0]
            infl = []
            if "ou_influence_count" in attr and attr["ou_influence_count"].data[k].value > 0:
                for i in range(min(attr["ou_influence_count"].data[k].value, used)):
                    infl.append((attr[f"ou_bone_{i}"].data[k].value, attr[f"ou_weight_{i}"].data[k].value))
            if not infl or sum(w for _, w in infl) <= 0:   # a new curve: nearest candidate bone
                best = min(candidates, key=lambda b: (_len(_sub(pts[0], bone_bind[b])) if b < len(bone_bind) else 1e30, b))
                infl = [(best, 1.0)]
            total = sum(w for _, w in infl)
            icount.append(len(infl))
            ibone += [b for b, _ in infl] + [0] * (MAX_INFLUENCES - len(infl))
            iweight += [w / total for _, w in infl] + [0.0] * (MAX_INFLUENCES - len(infl))
            if scalp_mesh:
                verts, tris, bvh = scalp_mesh
                hit = bvh.find_nearest(Vector(pts[0]))
                t = hit[2] if hit[2] is not None else -1
                bc = closest_on_triangle(pts[0], *(verts[i] for i in tris[t]))[1] if t >= 0 else (0.0, 0.0)
                rtri.append(t)
                rbary += list(bc)
        n = len(icount)
        fpg = params.get("followPerGuide", 0)
        offs = json.loads(ob.get("ou_follow_offsets", "[]"))
        if len(offs) != n * fpg * 4:   # curves added / removed: regenerate (TressFX-style disc around the root tangent)
            rng, offs = Rng(0x0F011 + n), []
            radius = params.get("followRootRadius", 1.0)
            for k in range(n):
                p0, p1 = rest[k * pps * 4:k * pps * 4 + 3], rest[(k * pps + 1) * 4:(k * pps + 1) * 4 + 3]
                t = _norm(_sub(p1, p0))
                a = _norm(_cross(t, (0.0, 0.0, 1.0) if abs(t[2]) < 0.9 else (1.0, 0.0, 0.0)), (1.0, 0.0, 0.0))
                b = _cross(t, a)
                for _ in range(fpg):
                    r, th = radius * math.sqrt(rng.uniform()), 2 * math.pi * rng.uniform()
                    o = _add(_mul(a, r * math.cos(th)), _mul(b, r * math.sin(th)))
                    offs += [o[0], o[1], o[2], rng.uniform()]
        grp = {k: v for k, v in params.items() if k != "followRootRadius"}
        grp.update({"restPositions": rest, "influenceCount": icount, "influenceBone": ibone, "influenceWeight": iweight,
                    "rootTriangle": rtri, "rootBarycentric": rbary, "strandUV": [], "followRootOffsets": offs})
        out["groups"].append(grp)
    ends = {}
    for e in col.objects:
        if e.type == 'EMPTY' and "ou_collider" in e:
            ends.setdefault(e["ou_collider_index"], {})[e["ou_collider_end"]] = e
    for i in sorted(ends):
        e0 = ends[i]["p0"]
        c = json.loads(e0["ou_collider"])
        c["p0"] = [v * UNITS_PER_METRE for v in e0.matrix_world.translation]
        c["radius"] = e0.empty_display_size * max(e0.scale) * UNITS_PER_METRE
        c["p1"] = [v * UNITS_PER_METRE for v in ends[i]["p1"].matrix_world.translation] if "p1" in ends[i] else c["p0"]
        out["colliders"].append(c)
    with open(path, "w") as f:
        json.dump(out, f)
    return out


# ---- UI operators ---------------------------------------------------------------------------------------------------
from bpy_extras.io_utils import ExportHelper, ImportHelper  # noqa: E402


class OU_OT_import_groom(bpy.types.Operator, ImportHelper):
    bl_idname = "ou.import_hair_groom"
    bl_label = "Import OpenUnderworld groom (.json)"
    filename_ext = ".json"

    def execute(self, context):
        import_groom(self.filepath)
        return {'FINISHED'}


class OU_OT_export_groom(bpy.types.Operator, ExportHelper):
    bl_idname = "ou.export_hair_groom"
    bl_label = "Export OpenUnderworld groom (.json)"
    filename_ext = ".json"
    scalp: bpy.props.StringProperty(name="Scalp mesh (triangle attachment)", default="")

    def execute(self, context):
        export_groom(self.filepath, self.scalp or None)
        return {'FINISHED'}


def _menu_import(self, context): self.layout.operator(OU_OT_import_groom.bl_idname, text="OpenUnderworld groom (.json)")
def _menu_export(self, context): self.layout.operator(OU_OT_export_groom.bl_idname, text="OpenUnderworld groom (.json)")


def register():
    bpy.utils.register_class(OU_OT_import_groom)
    bpy.utils.register_class(OU_OT_export_groom)
    bpy.types.TOPBAR_MT_file_import.append(_menu_import)
    bpy.types.TOPBAR_MT_file_export.append(_menu_export)


def unregister():
    bpy.types.TOPBAR_MT_file_import.remove(_menu_import)
    bpy.types.TOPBAR_MT_file_export.remove(_menu_export)
    bpy.utils.unregister_class(OU_OT_export_groom)
    bpy.utils.unregister_class(OU_OT_import_groom)


# ---- headless entry -------------------------------------------------------------------------------------------------
def _main(argv):
    if not argv:
        return
    cmd, rest = argv[0], argv[1:]
    opt = {rest[i]: rest[i + 1] for i in range(len(rest) - 1) if rest[i].startswith("--")}
    if cmd == "import":
        g = import_groom(rest[0])
        print(f"ou_hair_groom: imported {len(g['groups'])} groups, {len(g.get('colliders', []))} colliders")
        if "--save" in opt:
            bpy.ops.wm.save_as_mainfile(filepath=opt["--save"])
    elif cmd == "export":
        cand = [int(x) for x in opt["--candidates"].split(",")] if "--candidates" in opt else None
        out = export_groom(rest[0], opt.get("--scalp"), cand)
        print(f"ou_hair_groom: exported {len(out['groups'])} groups, {sum(len(g['influenceCount']) for g in out['groups'])} guides")
    else:
        raise SystemExit(f"ou_hair_groom: unknown command {cmd}")


if __name__ == "__main__":
    _main(sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else [])
