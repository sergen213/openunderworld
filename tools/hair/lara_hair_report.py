#!/usr/bin/env python3
"""Measurements and previews of Lara's original hair from an ou-lara-hair dump (docs/hair/LARA_GROOM.md).

usage: lara_hair_report.py <dumpDir>      (the <outDir> given to ou-lara-hair)

Writes, per outfit directory: tex_<id>.png / tex_<id>_alpha.png for the hair and tie textures, preview_<view>.png
(front, side, back, top: hair textured, the rest of the head grey, cloth particles red), and <dumpDir>/summary.json
with the numbers the doc quotes. Needs numpy and Pillow. Game data stays in <dumpDir>.
"""
import json
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

HEAD = 17


def srgb_to_lin(c):
    c = c / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def lin_to_srgb(c):
    c = np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(np.maximum(c, 0), 1 / 2.4) - 0.055)
    return np.clip(c * 255.0, 0, 255)


def load_tex(d, tex):
    return np.fromfile(d / tex["raw"], np.uint8).reshape(tex["height"], tex["width"], 4)


def colour_stats(rgba):
    """Average colour of the opaque texels (alpha >= 128): plain sRGB mean and linear mean re-encoded."""
    px = rgba.reshape(-1, 4)
    op = px[px[:, 3] >= 128, :3].astype(np.float64)
    rows = np.array_split(rgba, 4, axis=0)  # texture v quarters (root .. tip of a card, top to bottom)
    quarters = []
    for q in rows:
        p = q.reshape(-1, 4)
        p = p[p[:, 3] >= 128, :3].astype(np.float64)
        quarters.append([round(x, 1) for x in p.mean(0)] if len(p) else None)
    lin = srgb_to_lin(op).mean(0)
    return {
        "opaqueFraction": round(float((px[:, 3] >= 128).mean()), 3),
        "meanSrgb": [round(float(x), 1) for x in op.mean(0)],
        "linearMeanAsSrgb": [round(float(x), 1) for x in lin_to_srgb(lin)],
        "linearMean": [round(float(x), 4) for x in lin],
        "medianSrgb": [round(float(x), 1) for x in np.median(op, 0)],
        "meanSrgbByVQuarter": quarters,
    }


def chain_metrics(sk):
    parts = sk["cloth"]["particles"]
    groups = {}
    for i, p in enumerate(parts):
        groups.setdefault(p["group"], []).append(i)
    out = []
    for g, idx in sorted(groups.items()):
        children = {}
        for i in idx:
            if parts[i]["pred"] >= 0:
                children.setdefault(parts[i]["pred"], []).append(i)
        strands = []
        for r in (i for i in idx if parts[i]["pred"] < 0):
            chain = [r]
            while chain[-1] in children:
                chain.append(children[chain[-1]][0])
            pts = [np.array(parts[i]["bind"]) for i in chain]
            segs = [float(np.linalg.norm(b - a)) for a, b in zip(pts, pts[1:])]
            strands.append({
                "bones": [parts[i]["bone"] for i in chain],
                "root": [round(x, 2) for x in pts[0]],
                "tip": [round(x, 2) for x in pts[-1]],
                "segmentLengths": [round(s, 2) for s in segs],
                "length": round(sum(segs), 2),
            })
        links = [l for l in sk["cloth"]["links"] if parts[l["a"]]["group"] == g]
        out.append({"group": g, "particles": len(idx), "constraints": len(links),
                    "pinned": sum(parts[i]["pinned"] for i in idx), "strands": strands})
    return out


def classify(outfit):
    """Hair materials: those of any submesh touching a chain bone (113..152). Tie = one with a category-1 texture."""
    mats = {s["material"] for s in outfit["submeshes"] if s["hairTouchedVerts"] > 0}
    roles = {}
    for s in outfit["submeshes"]:
        if s["material"] not in mats:
            continue
        cats = {t["category"] for t in s.get("materialTextures", [])}
        roles[s["material"]] = "tie" if 1 in cats else ("cards" if s["blend"] != "opaque" else "cap")
    return roles


def load_groups(d, outfit, roles):
    """Vertices (bind position, uv, skin) and triangles of each dumped submesh, tagged with its hair role or 'head'."""
    groups = []
    for s in outfit["submeshes"]:
        if not s.get("objGroup"):
            continue
        sk = json.load(open(d / f"{s['objGroup']}.skin.json"))
        p = np.array([v["p"] for v in sk["vertices"]], np.float64)
        uv = np.array([v["uv"] for v in sk["vertices"]], np.float64)
        b = np.array([v["b"] for v in sk["vertices"]], np.int32)
        w = np.array([v["w"] for v in sk["vertices"]], np.float64) / 255.0
        t = np.array(sk["triangles"], np.int64).reshape(-1, 3)
        groups.append({"sub": s, "role": roles.get(s["material"], "head"), "p": p, "uv": uv, "b": b, "w": w, "t": t})
    return groups


def area(g):
    P = g["p"][g["t"]]
    return float(np.linalg.norm(np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0]), axis=1).sum() / 2)


def components(g):
    """Connected triangle islands (shared position, not index: cards are often split at UV seams) = card count."""
    key = {tuple(np.round(p, 3)): i for i, p in enumerate(g["p"])}
    canon = np.array([key[tuple(np.round(p, 3))] for p in g["p"]])
    parent = list(range(len(g["p"])))

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    for t in canon[g["t"]]:
        for a, b in ((t[0], t[1]), (t[1], t[2])):
            ra, rb = find(a), find(b)
            if ra != rb:
                parent[ra] = rb
    roots = {find(i) for i in set(canon[g["t"]].ravel())}
    return len(roots)


def bbox(p):
    return {"min": [round(float(x), 1) for x in p.min(0)], "max": [round(float(x), 1) for x in p.max(0)]}


def chain_weight(g, lo, hi):
    """Per vertex, the summed weight on bones lo..hi."""
    return (((g["b"] >= lo) & (g["b"] <= hi)) * g["w"]).sum(1)


def scalp_metrics(groups):
    cap = [g for g in groups if g["role"] == "cap"]
    if not cap:
        return None
    p = np.concatenate([g["p"] for g in cap])
    front = p[p[:, 1] < -10]  # -y faces forward
    # hairline: per 4-unit x slice, the lowest cap vertex in front of the ears (y < -10)
    line = []
    for x0 in range(-24, 24, 4):
        s = front[(front[:, 0] >= x0) & (front[:, 0] < x0 + 4)]
        if len(s):
            k = s[:, 2].argmin()
            line.append([round(float(v), 1) for v in s[k]])
    # crown ridge: per 4-unit y slice the highest cap vertex (x of it shows where the top sits / a parting would run)
    ridge = []
    for y0 in range(-24, 36, 4):
        s = p[(p[:, 1] >= y0) & (p[:, 1] < y0 + 4)]
        if len(s):
            k = s[:, 2].argmax()
            ridge.append([round(float(v), 1) for v in s[k]])
    back, side = p[p[:, 1] > 10], p[np.abs(p[:, 0]) > 18]
    c = np.array([0.2, 5.2, 481.7])  # scalp sphere fit (proxies()); shell radii show the cap's layers
    r = np.linalg.norm(p - c, axis=1)
    return {"bbox": bbox(p), "vertices": int(len(p)), "frontHairline": line, "crownRidge": ridge,
            "napeLowest": [round(float(v), 1) for v in back[back[:, 2].argmin()]],
            "sideLowest": [round(float(v), 1) for v in side[side[:, 2].argmin()]],
            "radiusPercentiles5_50_95": [round(float(x), 1) for x in np.percentile(r, [5, 50, 95])]}


def seg_dist(q, a, b):
    ab = b - a
    t = np.clip(((q - a) @ ab) / max(float(ab @ ab), 1e-9), 0, 1)
    return np.linalg.norm(q - (a + t[:, None] * ab), axis=1)


def proxies(groups, allbody, bones):
    """Collision proxy fits in the bind pose (model space). Radii are percentiles of skin-vertex distances, so a
    proxy sits just inside the skin / clothes the hair must stay out of."""
    out = {}
    cap = np.concatenate([g["p"] for g in groups if g["role"] == "cap"])
    # scalp sphere: least-squares sphere through the cap vertices
    A = np.c_[2 * cap, np.ones(len(cap))]
    sol, *_ = np.linalg.lstsq(A, (cap ** 2).sum(1), rcond=None)
    c = sol[:3]
    d = np.linalg.norm(cap - c, axis=1)
    out["scalpSphere"] = {"centre": [round(float(x), 1) for x in c], "radiusFit": round(float(math.sqrt(sol[3] + c @ c)), 1),
                          "capDistP05": round(float(np.percentile(d, 5)), 1), "capDistP50": round(float(np.median(d)), 1)}
    face = [allbody[b] for b in range(18, 52) if b in allbody]  # face bones 18..51 (jaw, lips, cheeks, brows)
    if face:
        f = np.concatenate(face)
        fc = f.mean(0)
        out["faceSphere"] = {"centre": [round(float(x), 1) for x in fc], "vertices": int(len(f)),
                             "radiusP75": round(float(np.percentile(np.linalg.norm(f - fc, axis=1), 75)), 1),
                             "minY": round(float(f[:, 1].min()), 1), "minZ": round(float(f[:, 2].min()), 1)}

    def capsule(bone_pts, a_bone, b_bone, pct=75):
        if bone_pts is None or not len(bone_pts):
            return None
        a, b = np.array(bones[a_bone]["bind"]), np.array(bones[b_bone]["bind"])
        r = seg_dist(bone_pts, a, b)
        return {"from": a_bone, "to": b_bone, "a": [round(float(x), 1) for x in a], "b": [round(float(x), 1) for x in b],
                f"radiusP{pct}": round(float(np.percentile(r, pct)), 1), "radiusP50": round(float(np.median(r)), 1),
                "vertices": int(len(bone_pts))}

    out["neck"] = capsule(allbody.get(16), 16, 17)
    out["upperSpine"] = capsule(allbody.get(15), 15, 16)
    out["lowerSpine"] = capsule(allbody.get(14), 14, 15)
    out["leftShoulder"] = capsule(allbody.get(52), 52, 53)    # +x = Lara's left (left hand 55, docs/GAMEPLAY.md)
    out["rightShoulder"] = capsule(allbody.get(77), 77, 78)
    def pts(bs, a_bone, b_bone):  # vertices of bones `bs` that project inside the a..b segment (upper-arm skin uses twist bones)
        q = [allbody[b] for b in bs if b in allbody]
        if not q:
            return None
        q = np.concatenate(q)
        a, b = np.array(bones[a_bone]["bind"]), np.array(bones[b_bone]["bind"])
        t = ((q - a) @ (b - a)) / float((b - a) @ (b - a))
        return q[(t > 0) & (t < 1)]

    out["leftUpperArm"] = capsule(pts([53, 72, 73, 74, 75, 76], 53, 54), 53, 54)  # arm bone lists: docs/GAMEPLAY.md "Wetness"
    out["rightUpperArm"] = capsule(pts([78, 97, 98, 99, 100, 101], 78, 79), 78, 79)
    b15 = allbody.get(15)
    if b15 is not None:
        gear = b15[(b15[:, 1] > 25) & (b15[:, 2] > 355)]
        if len(gear):
            out["backGear"] = {"vertices": int(len(gear)), **bbox(gear)}  # backpack / harness / tank behind the shoulder blades
    return out


def shade_tri(P, view):
    n = np.cross(P[1] - P[0], P[2] - P[0])
    ln = np.linalg.norm(n)
    if ln < 1e-9:
        return 0.6
    return 0.35 + 0.65 * abs(float(np.dot(n / ln, view)))


VIEWS = {  # (screen x axis, screen y axis (up), towards-viewer axis)
    "front": (np.array([1, 0, 0]), np.array([0, 0, 1]), np.array([0, -1, 0])),
    "side": (np.array([0, 1, 0]), np.array([0, 0, 1]), np.array([1, 0, 0])),
    "back": (np.array([-1, 0, 0]), np.array([0, 0, 1]), np.array([0, 1, 0])),
    "top": (np.array([1, 0, 0]), np.array([0, 1, 0]), np.array([0, 0, 1])),
}


def render(groups, texmap, parts, path, view, size=900):
    sx, sy, sz = VIEWS[view]
    allp = np.concatenate([g["p"] for g in groups])
    allp = allp[(np.abs(allp[:, 0]) < 40) & (allp[:, 2] > 430)]  # frame the head; some head-skinned submeshes reach the hands
    lo = np.array([allp @ sx, allp @ sy]).min(1) - 5
    hi = np.array([allp @ sx, allp @ sy]).max(1) + 5
    scale = (size - 20) / float((hi - lo).max())
    img = Image.new("RGB", (size, size), (40, 44, 52))
    dr = ImageDraw.Draw(img)

    def proj(q):
        return [(10 + (float(v @ sx) - lo[0]) * scale, size - 10 - (float(v @ sy) - lo[1]) * scale) for v in q]

    tris = []
    for g in groups:
        tex = texmap.get(g["sub"]["diffuse"]) if g["role"] in ("cap", "cards", "tie") else None
        for t in g["t"]:
            P = g["p"][t]
            depth = float((P @ sz).mean())
            if tex is not None:
                u, v = g["uv"][t].mean(0)
                h, w = tex.shape[:2]
                c = tex[int((v % 1) * (h - 1)), int((u % 1) * (w - 1))]
                if g["role"] == "cards" and c[3] < 128:
                    continue
                col = c[:3].astype(np.float64)
                if g["role"] == "tie":
                    col = np.array([0.38, 0.353, 0.314]) * col  # tie PS (lib 52): albedo = texture (white) x c101
            else:
                col = np.array([150.0, 150.0, 150.0])
            tris.append((depth, P, col * shade_tri(P, sz)))
    tris.sort(key=lambda x: x[0])
    for _, P, col in tris:
        dr.polygon(proj(P), fill=tuple(int(min(255, c)) for c in col))
    for p in parts:
        (x, y), = proj([np.array(p["bind"])])
        dr.ellipse([x - 3, y - 3, x + 3, y + 3], fill=(230, 40, 40) if not p["pinned"] else (250, 220, 40))
    img.save(path)


def main():
    root = Path(sys.argv[1])
    summary = {}
    for name in json.load(open(root / "index.json")):
        d = root / name
        outfit = json.load(open(d / "outfit.json"))
        roles = classify(outfit)
        info = {"skeletons": [], "hairMaterials": {str(k): v for k, v in roles.items()}}
        sk153 = next((s for s in outfit.get("skeletons", []) if s["cloth"]["particles"]), None)
        for sk in outfit.get("skeletons", []):
            info["skeletons"].append({"renderModel": sk["renderModel"], "bones": sk["boneCount"],
                                      "clothParticles": len(sk["cloth"]["particles"])})
        if not roles or sk153 is None:
            summary[name] = info
            continue
        bones = sk153["bones"]
        info["attachBones"] = {b: bones[b]["bind"] for b in (16, HEAD, 113, 114, 115)}
        info["chains"] = chain_metrics(sk153)
        info["originalCloth"] = sk153.get("chainCloth", [])  # tru.exe's per-group parameters and collision shapes (default mode)
        # submeshes per role
        per = {}
        for s in outfit["submeshes"]:
            r = roles.get(s["material"])
            if r:
                e = per.setdefault(r, {"submeshes": [], "vertices": 0, "triangles": 0})
                e["submeshes"].append({"origin": s["origin"].split("#")[-1], "submesh": s["submesh"], "material": s["material"],
                                       "blend": s["blend"], "alphaRef": s["alphaRef"], "doubleSided": s["doubleSided"],
                                       "vertices": s["vertices"], "triangles": s["triangles"],
                                       "textures": s.get("materialTextures", []), "psParams": s.get("psParams", [])})
                e["vertices"] += s["vertices"]
                e["triangles"] += s["triangles"]
        info["roles"] = per
        groups = load_groups(d, outfit, roles)
        hair = [g for g in groups if g["role"] in ("cap", "cards", "tie")]
        for r in ("cap", "cards", "tie"):
            gs = [g for g in hair if g["role"] == r]
            if gs:
                p = np.concatenate([g["p"] for g in gs])
                per[r]["bbox"] = bbox(p)
                pony = np.concatenate([chain_weight(g, 116, 122) for g in gs])
                front = np.concatenate([chain_weight(g, 123, 152) for g in gs])
                per[r]["verticesOnPonytailBones"] = int((pony > 0).sum())
                per[r]["verticesMostlyPonytail"] = int((pony >= 0.5).sum())
                per[r]["verticesOnFrontChainBones"] = int((front > 0).sum())
                per[r]["maxFrontChainWeight"] = round(float(front.max()), 3)
                per[r]["verticesHeadOnly"] = int(((pony == 0) & (front == 0)).sum())
                per[r]["area"] = round(sum(area(g) for g in gs), 1)
                per[r]["islands"] = sum(components(g) for g in gs)
                # islands of the ponytail: cards whose vertices are mostly on 116..122
                per[r]["ponytailIslands"] = sum(components({"p": g["p"], "t": g["t"][chain_weight(g, 116, 122)[g["t"]].mean(1) >= 0.5]})
                                                for g in gs if (chain_weight(g, 116, 122) >= 0.5).any())
        cards = [g for g in hair if g["role"] == "cards"]
        if cards:
            p = np.concatenate([g["p"] for g in cards])
            pony = np.concatenate([chain_weight(g, 116, 122) for g in cards])
            tail = p[pony >= 0.5]
            if len(tail):
                info["ponytailMesh"] = {"bbox": bbox(tail), "tipY": round(float(p[:, 1].max()), 1),
                                        "widthX": round(float(np.ptp(tail[:, 0])), 1), "depthZ": round(float(np.ptp(tail[:, 2])), 1)}
        info["scalp"] = scalp_metrics(groups)
        # body surfaces the hair can reach (bind pose): back of the torso and shoulders
        bp = json.load(open(d / "body_points.json"))
        body = bp.get(str(next(i for i, s in enumerate(outfit["skeletons"]) if s is sk153)), {})
        allbody = {int(b): np.array(v, np.float64).reshape(-1, 3) for b, v in body.items()}
        nonhair = np.concatenate([v for b, v in allbody.items() if not (113 <= b <= 152)])
        band = nonhair[(nonhair[:, 2] > 330) & (nonhair[:, 2] < 470) & (np.abs(nonhair[:, 0]) < 30)]
        info["backSurface"] = {f"z{z}": round(float(band[(band[:, 2] >= z) & (band[:, 2] < z + 20), 1].max()), 1)
                               for z in range(330, 470, 20) if ((band[:, 2] >= z) & (band[:, 2] < z + 20)).any()}
        prox = {}
        for b in (14, 15, 16, HEAD, 52, 53, 77, 78, 102, 103, 104, 105):
            if b in allbody:
                q = allbody[b]
                c = np.array(bones[b]["bind"])
                prox[b] = {"vertices": int(len(q)), "bbox": bbox(q), "centroid": [round(float(x), 1) for x in q.mean(0)],
                           "bind": [round(x, 1) for x in c]}
        info["bodyBones"] = prox
        info["proxies"] = proxies(groups, allbody, bones)
        # textures
        texmap, texinfo = {}, {}
        hair_tex = {t["id"] for e in per.values() for s in e["submeshes"] for t in s["textures"]}
        for t in outfit.get("textures", []):
            if t["id"] in hair_tex and t["decoded"]:
                a = load_tex(d, t)
                texmap[t["id"]] = a
                Image.fromarray(a, "RGBA").save(d / f"tex_{t['id']}.png")
                Image.fromarray(a[..., 3], "L").save(d / f"tex_{t['id']}_alpha.png")
                texinfo[t["id"]] = {"width": t["width"], "height": t["height"], "format": t["format"], "mips": t["mips"],
                                    "colour": colour_stats(a)}
        info["textures"] = texinfo
        for v in VIEWS:
            render(groups, texmap, sk153["cloth"]["particles"], d / f"preview_{v}.png", v)
        summary[name] = info
        print(name, {r: (e["vertices"], e["triangles"]) for r, e in per.items()})
    json.dump(summary, open(root / "summary.json", "w"), indent=1, default=lambda o: o.tolist() if hasattr(o, "tolist") else str(o))


if __name__ == "__main__":
    main()
