# Strand hair: skeletal binding

How strand roots follow Lara's skeleton. Code: `src/hair/Binding.{hpp,cpp}`, data in `hair::Group`
(`ASSET_PIPELINE.md`). Tags: **[O]** observed, **[I]** inferred.

## Root skinning (bones, 1..16 influences)

A root is skinned like a mesh vertex: root′ = Σᵢ wᵢ · palette[boneᵢ] · root, with `palette = anim::skinPalette(skeleton,
pose)` (bind model space → posed model space, ENGINE_ARCHITECTURE.md §1.2) and then `Instance::toWorld`. Each guide stores
`influenceCount` (1..16) and a fixed stride of 16 bone / weight slots; only the first `influenceCount` are used, so a
one-bone root costs one matrix. `hair::skinPoint` is the CPU reference (tests, RefSolver); the GPU skin pass does the same
per substep with the prev → current palette.

- **Lara: one influence (the head, bone 17) for every root.** [O, LARA_GROOM.md "Hair bones"] all hair roots are rigid on
  17 — the attach points 113..115 never animate and facial bones never touch the hair — so one influence is exact and 16
  would only cost bandwidth. The authored parameter `headBone` (assets/hair/lara_groom.json) selects it.
- **Up to 16** is there for grooms whose roots sit on deforming skin (other characters, fur, a scalp skinned to several
  bones): `bindNearestBones(group, boneBind, candidates, maxInfluences, cutoff)` gives each root its nearest candidate
  bones with inverse-square weights, dropping bones beyond `cutoff` × the nearest distance, renormalised.
- The rest frame of a strand (for global / local shape constraints) is the skinned root transform; nothing in the groom
  depends on bone rotations at bind time because the bind pose has none (docs/formats/ANIMATION.md).

## Triangle attachment (optional)

`bindRootsToTriangles(group, verts, tris)` stores the closest triangle and barycentrics (b1, b2) per root
(`rootTriangle`, `rootBarycentric`; b0 = 1 − b1 − b2) and returns the worst root-to-surface distance. The Blender
exporter does the same against a chosen mesh (`--scalp`). The data is meant for a backend that skins the three
corners and interpolates, so roots follow deformations that bone weights alone miss (facial animation under a fringe,
a stretching scalp). **Planned:** the GPU skin pass (`hair_skin.comp`) does not read it yet and skins roots with their
bone influences only.
For Lara it is not needed: the cap is skinned to bone 17 alone [O], so the triangle and the bone give the same root.

## Per-outfit pivots

All ten outfits share one hair asset, but the chain bones' pivots differ (LARA_GROOM.md "Ponytail and tie": up to 13 units
on the wetsuits) [O]. The bind pose has no rotations, so moving a groom from one skeleton to another is an exact
per-bone translation: `rebind(groom, fromBind, toBind)` moves every strand by its weighted bone delta and every collider
end by its bone's delta; `bindToSkeleton(groom, boneBind)` does that when the groom carries the `boneBind` it was made
for, then records the new skeleton and validates (bone range). Lara's generator binds each outfit's groom to that
outfit's own skeleton directly: the ponytail centre line comes from that outfit's chain 116..122, the colliders from its
bone pivots; strands bound to 17 are unaffected by chain pivots.

## Timing: no one-frame lag

ENGINE_ARCHITECTURE.md §2.4: the palette handed to the hair pass is the one `LaraMeshes::pose` builds for the frame
being drawn (`World::pose(alpha)`), so roots are skinned with the same pose as the body in the same command buffer.
Cutscenes pass the stream's world-space bones (`toWorld` = identity). Resets on discontinuities (load, respawn, cut,
teleport, outfit change) re-pose strands to the bind shape skinned by the new palette.

## What the legacy chains still do

The original hair bones (113..152) keep being simulated by `anim::HairSim` / `cine::ChainCloth` and posed (saves,
replays, the Original preset). The strand groom never writes them. They serve the groom as references: the ponytail's
centre line (116..122) and the six front locks' rest polylines (123..152) are read from them at generation time.

## Checks

`HairGroom.SkinningAndRebinding` (palette skinning with 1 and 2 influences; a pivot change moves only what is bound to
the moved bone, collider ends follow their bones), `HairGroom.NearestBoneAndTriangleBinding` (nearest bone, roots on a
plane get exact barycentrics), `HairGroomLara.*` (every root of every outfit pinned and bound to 17).
