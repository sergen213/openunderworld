# Hair system licensing rules

Date: 2026-12-12. Tags: **[O]** observed, **[I]** inferred, **[U]** unknown. This is engineering guidance, not legal advice.

## 1. Our repository

OpenUnderworld is **source-available, not open source**: "All rights reserved", viewing/personal builds allowed,
redistribution not allowed [O: `LICENSE` §1-2]. Third-party code "remain[s] under [its] own licenses" [O: `LICENSE` §4].
So any code we vendor must carry a licence that (a) lets us include it in a proprietary-licensed repo and (b) we can honour
by shipping its notice. MIT does both. The Unreal Engine EULA does not (see §3).

Existing precedent: `third_party/fidelityfx-sdk/` (AMD, MIT) with `LICENSE.txt` + `README.md` naming upstream tag and
commit, installed to `share/licenses/openunderworld/fidelityfx-sdk/` in the AppImage [O: `third_party/fidelityfx-sdk/README.md`].
TressFX code must follow the same pattern: `third_party/tressfx/` + `LICENSE.txt` (copy of upstream `license.txt`) +
`README.md` (upstream URL, commit `ba0bdacdfb964e38522fda812bf23169bc5fa603`, list of files taken and local edits).

## 2. TressFX 4.1 standalone — MIT, usable

- Repository licence file: `license.txt`, MIT, "Copyright (c) 2020 Advanced Micro Devices, Inc." [O: clone root].
- Every source file under `src/` and `tool/` that has a header carries the full MIT text, "Copyright (c) 2019 Advanced
  Micro Devices, Inc." (2017 for `MarchingCubesTables.h`) [O: header scan of 71 files; only `CMakeLists.txt` files have no
  header]. No file carries an Epic, Apache, GPL or other header [O: `git grep -i 'epic games|unreal|nvidia'` finds only
  comments about Unreal conventions, no foreign code].
- `src/MarchingCubesTables.h` cites Paul Bourke's polygonise tables, "public domain" [O: lines 3-4]. Debug-only for us.
- Cauldron (submodule, used by the sample only): MIT, AMD 2019 [O: `cauldron/license.txt` at `5acc1260`]. We do not need it.
- Duties when we copy MIT files: keep each file's copyright + permission header, ship `license.txt` with the binaries'
  licence bundle, and mark our modifications (MIT does not require marking; our provenance rules do — see
  `SOURCE_PROVENANCE.md`).
- **Sample art** (`bin/Objects/RatBoy/*`, `bin/Objects/HairAsset/Ratboy/*`, `bin/DefaultWhite.png`): sits in the MIT repo but
  MIT talks about "Software"; the art's own licence is not stated [U]. Rule: use Ratboy files only as **local test input**
  in `hair-research/`, never commit them to our repo or ship them.
- Trademarks: "AMD", "TressFX", "Radeon" are AMD trademarks [O: README "Attribution"]. MIT grants no trademark rights. We
  may say "uses code from AMD TressFX 4.1 (MIT)"; we must not call our system "AMD TressFX 5.0" or imply AMD endorsement.

## 3. TressFX 5.0 Unreal patches — not usable as code

- Distributed only as a patch to Unreal Engine inside `GPUOpenSoftware/UnrealEngine` (branches `TressFX5-4.27`,
  `TressFX5-5.4.4`), which needs a registered UE account linked to GitHub [O: https://gpuopen.com/unreal-engine/,
  https://gpuopen.com/tressfx/; anonymous access returns 404, see `UPSTREAM_RESEARCH.md` §6].
- The patch modifies Epic files (`DeferredShadingRender.cpp`, `LightRendering.cpp`, `ShadowRendering.h`,
  `MaterialTemplate.ush`, ...) [O: 5.0 guide p.10, p.6]. Those changes are derivative of UE Engine Code and fall under the
  Unreal Engine EULA [I, very likely].
- The plugin (`Engine/Plugins/AMD/TressFX`) is AMD-authored but built on UE types (UObject, RHI, RDG, vertex factories,
  editor modules) [O: 5.0 guide pp.11-12]. Its per-file headers are **[U]** (we cannot see them). The GDC22 slides state
  "Epic Games is the owner of the Unreal Engine and owns the right of UE4 source codes and editors" [O: slides p.41].
- AMD's articles and guide call TressFX "open source, MIT license" for the library [O: gpuopen.com/tressfx "Open source,
  MIT license"], but that statement sits next to the 4.1 standalone download; nothing public says the UE patch files are MIT.
- **Unreal Engine EULA, new version for UE 5.9 (effective 2026-12-10)**: you may now publish engine source publicly, but
  "Engine code stays under the EULA, and you can't distribute it in a way that would require it to be licensed under other
  terms. Your own code that isn't derived from the engine is yours to license as you choose."
  [O: https://www.unrealengine.com/news/whats-changing-in-the-unreal-engine-eula-with-5-9]. Earlier EULAs allowed sharing
  only with other licensees [O: same page]. So even if AMD's fork becomes public, UE-derived parts remain EULA-only code
  and cannot enter our non-UE product.
- The fork was still 404 anonymously on 2026-12-12, two days after the new EULA [O].

**Rule:** no file, snippet, shader, constant table or structure layout from any UE branch (TressFX 4.22, 5.0/4.27,
5.0/5.4.4) or from UE itself (`HairBsdf`, `ShadingModels.ush`, Lumen, Groom/HairStrands plugin) enters this repo. Nobody
working on this repo should read that code while implementing the matching feature (clean-room separation) [rule].
If a developer with UE access reads the patch, they may write a **behaviour** description (what it does, not how it is
coded) for someone else to implement; that note must be tagged as such in `SOURCE_PROVENANCE.md`.

## 4. Public AMD documents — reference only

TressFX 5.0 Developer Guide, GDC22 slides, GPUOpen articles: © AMD, "No license, including implied or arising by estoppel,
to any intellectual property rights is granted by this document" [O: guide p.59 disclaimer; slides p.41]. We may read them
and implement the described behaviour in our own code. We do not copy their text or images into the repo beyond short
quotes with citation.

## 5. Other sources

| Source | Licence | Use |
|---|---|---|
| Research papers (Marschner 2003, d'Eon 2011, Karis 2016 notes, Zinke 2008, Yuksel 2008, Han & Harada 2012, Müller FTL 2012) | publisher copyright; algorithms are not copyrightable | Implement from equations in our own code; cite in comments. |
| Scthe/TressFX-OpenGL `8ccfa0d9`, Scthe/Rust-Vulkan-TressFX `d7eb02c9`, CaffeineViking/vkhr `6d26f5b9` | MIT [O: GitHub API] | Cross-check only. Rust-Vulkan-TressFX colour grading is "based closely on Unreal Engine 4 implementation" [O: its README] → never take that part. vkhr's sample "Lara Croft's ponytail" asset: origin/licence [U] → do not take. |
| Khronos/LunarG tools, shaderc/glslang (our existing `glslc`), DXC | Apache-2.0 / LLVM / MS | Build-time tools only, already used by this repo [O: `CMakeLists.txt:65`, `:112`; `tools/ffx_shaders.py` per fidelityfx README]. Not shipped as code. |
| Tomb Raider: Underworld game data (Lara meshes, skeletons, textures) | © Square Enix / Crystal Dynamics | Read at runtime from the user's install, as today; generated hair assets derived from game data must not be committed or shipped [I: same rule the repo applies to all game data, `LICENSE` §4]. |

## 6. Checklist before merging any hair code

1. Every vendored file has its original MIT header and is listed in `third_party/tressfx/README.md` with upstream path.
2. Every new file says in its header whether it is (a) verbatim TressFX 4.1, (b) modified TressFX 4.1, or (c) our own code,
   and `SOURCE_PROVENANCE.md` agrees.
3. No identifiers, comments or constants traceable to UE TressFX/UE hair code.
4. `share/licenses/openunderworld/tressfx/license.txt` is installed by the AppImage packaging.
5. User-facing text says "TressFX 4.1-based strand hair with 5.0-class features implemented by OpenUnderworld", never
   "AMD TressFX 5.0".
