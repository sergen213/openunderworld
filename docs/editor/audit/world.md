# Phase 0 audit: world, level and entity data model (editor hook points)

Scope: how a unit (.drm) becomes runtime data, what an instance is, how transforms reach render and physics, and what an editor needs.
Paths are relative to `/mnt/1st4TB/Projects/openunderworld`.
Labels: [O] = read in code, [I] = my inference.

---

## (a) How it works now

### a1. The archive (bigfile) and DRMs

**Archive selection.**
- `cdc::BigfileSet(gameDir, specMask)` (`src/cdc/Cdc.hpp:68-73`) mounts `patch.000` first, then `bigfile.000`.
- `read(std::string_view path) -> std::optional<std::vector<uint8_t>>` returns the first archive that has the path.
- Language variants are chosen by `specMask` (`kSpecEnglish`). See LEVELS.md "Bigfile selection".

**DRM parsing.** `cdc::parseDrm(bytes)` (`Cdc.hpp:117`) accepts raw or CDRM-compressed bytes and returns `Drm`:
- `version`
- `dependencies` (names)
- `sections`, as `Section{type, id, specMask, data span, relocations span}`

**Section types** (`SectionType`, `Cdc.hpp:90`): General 0, Animation 2, Texture 5, Wave 6, DtpData 7, Script 8, ShaderLib 9, Material 10, Object 11, RenderResource 12.

**Pointers.**
- Internal: `cdc::internalPointer(section, off)`.
- External: `cdc::sectionPointers(drm, index)` → `Pointer{section, offset}`.
- Resource references keep the referenced section id in the data (`resourceRefType`).

**Writers already exist and round-trip** (`Cdc.hpp:131-200`):
- `toDrmImage`, `serializeDrm`
- `encodeRelocations`
- `compressCdrm`
- `encodeBigfileIndex`, `layoutBigfileSectors`

These are relevant only for an optional "bake to DRM" export. Game data must never be written.

**Importer.** `src/importer` is a read-only inventory and extract tool (`importer::extract`, `scan`). It is not used by the runtime.

### a2. Unit DRM → `formats::Unit`

`formats::Unit parseUnit(const cdc::Drm&)` (`Formats.hpp:313`; layout in `docs/formats/LEVELS.md`). Section 0 holds the `Level` struct:
- `+0x00` Terrain
- `+0x70` settings DTP
- `+0x74` unit data
- `+0x80` collision / portal frame offset
- `+0x90` cell groups

`Unit` fields (`Formats.hpp:230-330`):
- `intros`: `std::vector<Intro>`. Unit data `+0x10` and `+0x20`, two lists of 0x90-byte records.
- `imfs`: `std::vector<ImfPlacement>{matrix[16] column-major, dtpId, name, textures[4]}`. Instanced static meshes from cell group `+0x18`; for example, ballcourt has 3293.
- `streamGroups`: names of `pc-w\streamgroups\<name>.drm`, which hold terrain for big units.
- `exteriorTerrains`: sky or panorama terrain ids.
- `portals`: `std::vector<Portal>{toUnit, toSignal, signal, toStreamId, radius, min/max, quad, normal}`, converted to the render frame by `parseUnit`.
- `cameraSplines`, `plannerNodes`, `navGraphs`, `navLinks`, `wind`, `rainMap`.
- `environment`: fog, ambient, lights, sun.
- `playerObjectId`, `skyObject` / `skyOffsetZ` / `skyClears`, `weatherObjectId`, `scriptId` (the unit script), `flags`.

Related free functions:
- `parseIrradianceVolume(drm)` → probes.
- `lightFromDtp`, `objectLights`.
- `parseObjectList(text)`: `\tr8\pc-w\objectlist.txt`, mapping `uint16 id` → lower-case name (821 entries).
- `objectRenderModels(objectDrm)`: render-model section ids per object model.
- `objectFlags(objectDrm)`: ObjectBase oflags; `kObjectHiddenAtBirth` = 0x800000, `kObjectNoInstanceDraw` = 0x40000000.
- `objectBaseSection`.

### a3. What an instance is (original data)

`formats::Intro` (`Formats.hpp:118-160`, one 0x90-byte record):

| field | source offset | notes |
|---|---|---|
| `float rotation[3]` | +0x00 | Euler radians; matrix `Rx(x)·Ry(y)·Rz(z)` (`cdc_Matrix_Build_XYZOrder` 0x49D500). A second copy at +0x20 is not used. |
| `float position[3]` | +0x10 | render-terrain (unit) frame; no `Level+0x80` offset needed |
| `float scale[3]` | +0x40 | applied only if `flags[1] & 0x10` (`scaled()`); no retail intro sets it |
| `uint16_t objectId` | +0x50 | objectlist id; `0xFFFA` = `kMarkerObjectId` (pure marker, no object) |
| `uint16_t marker` | +0x52 | id that water volumes and others use to refer to markers |
| `int32_t uniqueId` | +0x58 | **stable instance id**; intro ids stay below 20000 |
| `uint8_t flags[4]` | +0x70 | `dormant(in)` = `flags[2] & 0x82`; `introHidden(in)` = `flags[2] & 0x10` |
| `std::optional<cdc::Pointer> data` | +0x78 | intro data: trigger shapes, enemy patrols, water params, 0x404 grapple block, 0x405 placedIn |
| `uint32_t scriptId` | +0x7C | type-8 script section id in the unit DRM |
| `spline`, `splineFlags/Mode/From/To` | +0x68, +0x62.. | spline mover |
| `patrolRecord/Paths/Mode` | enemy intro data | |

Notes:
- The initial animation (`+0x60`) is not kept.
- **There is no parent / attach field in the intro.** Parenting exists only at runtime:
  - `script::Runtime::anchor(uid)` returns `{hostUid, hmarkerId}`, set by script native instance 23.
  - Uber sections are child instances of the intro (`" @section k"`).
- Born children (reward-urn treasures) get synthetic uids: `bornUid(parent, birth) = parent | kBornUidBit(0x20000000) | birth<<24` (`Formats.hpp:163-170`). `birthIntros()` builds them.
- Transform helper: `void introMatrix(const Intro&, float out[16])` gives column-major `T·Rx·Ry·Rz·S` (`Formats.hpp:330`). `introModel(const script::Object&)` (`src/game/Objects.cpp:25`, duplicated in `Hazards.cpp:44`) gives the same without scale.

**Object type → assets.**
- objectId → name → `pc-w\<name>.drm`.
- That DRM's Object section (type 11, its id = object id) `+0` → ObjectBase DTP.
- `+0xA0` numModels, `+0xA4` Model DTPs.
- Model DTP `+0x64` → render model (section type 12, resource 26).
- Instances start on model 0.
- Uber objects (class 79): the intro itself is hidden, and each uber section record (model `+0x18`) is drawn as its own instance.

### a4. Terrain and static geometry

**Render terrain** is RenderResource sections in the unit DRM and its streamgroup DRMs. It has no transform and is drawn as-is (LEVELS.md "Cell terrain data").
- `decodeRenderResources(drm, warnings, origin, lights)` (`Formats.hpp:62`) splits terrain by node-tree leaf and light set (`MeshData::lightBoxes`).
- Terrain group bit `+0x0C & 2` → `SubMesh::shadowOnly`.

**Cells and BSP.** Cell group `+0x04` BSP nodes and `+0x10` cells are parsed for shape only. No visibility BSP is used. Portals between units drive streaming and the renderer's portal clip (`StreamedScene::unitMeshes`).

**IMF** = instanced static meshes. They are placed per record matrix and tagged `" @imf <name>"` (`Scene.cpp:294-298`). There is no uid. The only identity is (unit, IMF index), and the index is implicit (position in `Unit::imfs`).

**Collision terrain** comes from `collision::loadLevelCollision(drm)` (`src/collision/LevelCollision.cpp:240`): Terrain `+0x0C` TerrainGroups (0x50 bytes) → cdc `Mesh` (BIH). Its vertices are relative to `Level+0x80`, and the loader converts them to the unit frame.
- Terrain groups can be toggled at runtime: `CollisionMesh::setTerrainGroupEnabled(modelIndex, bool)`.
- Markup (ledges, poles, ladders, water boxes as type 10) lives in `CollisionMesh::markup`.
- Camera records live in `cameraRecords` and `focusPoints`.

### a5. Runtime representation of a loaded level

**`game::UnitData`** (`src/game/Game.hpp:1134-1175`), built by `UnitData loadUnitData(const cdc::BigfileSet&, const std::string& name)` (`src/game/Stream.cpp:283`). One per unit, in the unit frame:
- `name`, `col` (CollisionMesh incl. `findWater` markup), `portals`, `cameraSplines`, `drm` (`shared_ptr<const cdc::Drm>`: the raw DRM is kept for later re-parsing).
- Per-uid lists:
  - `checkpoints{id, pos, yaw}`
  - `grapples{uid, pos, kind, range, rope, model, sight}`
  - `pickups`, `births`, `weaponPickups`, `vehicles`, `bends`
  - `markers{uid, marker, pos}`: every intro
  - `breakables{uid, object, frame}`
  - `chapterLinks`, `cinematics`
- `spawn`, `music`, `playerObject`, `skyObject`, `wind`, `weatherObject`, `rainMap`, `levelFlags`, `flashlightSpot`.
- `std::shared_ptr<const scene::SceneData> scene`: an optional pre-decoded render payload from the background streamer.

**`game::LoadedUnit{UnitData data; vec3 offset; size_t markupBase;}`** (`Game.hpp:1177`). World position = unit-frame position + offset. The offset comes from portal relocation: `relocation(unit, from)`, tru.exe 0x5D13E0.

**`game::World`** (`Game.hpp:1258+`):
- `units()`, `currentUnit()`, `unitsVersion()` (bumped on every streaming change), `levelLoads()`.
- `enterUnit(unit, spawn, checkpointId)` drops all units, loads `unit` at offset 0, then its portal neighbours (`streamAround`, `attach`, `joinStreams`, async via `setAsyncStreaming(UnitLoader)`).
- `unitsChanged` → `rebuildCollision()` (`Stream.cpp:641`): `col_.clearParts()`, then `appendPart(u.data.col, u.offset)` per unit (markup moved by the offset), then `finishParts()`, then `tickObjectMarkup()`.

**Runtime instances are spread over several stores, all keyed by intro uid:**

1. **`script::Runtime::objects()`** → `const std::vector<script::Object>&` (`src/script/Script.hpp:578`).
   - `find(int32_t uid) -> const Object*`. The mutable `findMut` is private; public mutators are `setBody` and `setAnimPose`.
   - Created by `Runtime::setUnits(std::vector<UnitRef>)` → `addUnit(UnitRef)` → `introduce(u, program, intro, start)` (`src/script/Script.cpp:684-900`).
   - **Only some intros become Objects** (`Script.cpp:756`). An intro is skipped unless it is:
     - classified by name (`classify()`, `Script.cpp:105`: `*triggervolume` / `soundvolume` → Volume, `triggerplane` → Plane, `*switch*` / `*lever*` → Switch, `*door*` / `*gate*` → Door), or
     - scripted (`scriptId`), or
     - a spline mover, or
     - a scriptless `_pt_` receptacle.
   - **Plain static props are not Objects.**
   - Dormant intros go to `dormant_` until Birth (`born(uid)`).
2. **`ai::Enemies::all()`** → `std::vector<std::unique_ptr<Enemy>>` (`src/game/ai/Enemy.hpp:626`), built by `setUnits`.
3. **Breakables, bikes, pickups, grapples:** World members built from `UnitData` lists (`breakablePieces()`, `bikes()`, `pickedUp()`, `grappleTargetNow(uid)`).
4. **Uber runtime:** `uberRuntime_` / `uberData_` / `uberStates_`, keyed by uid (`uberState(uid)`, `uberSectionBody`, `uberSectionModel`, `uberSectionPose`).
5. **Render meshes:** `MeshData::origin` contains `" @intro <uid>"` (plus `" @dormant"`, `" @section k"`, `" @model m"`). ou-game indexes them in `ScriptedMeshes::index` (`src/app/game/main.cpp:398`).

**`script::Object`** (`Script.hpp:181-320`), the closest thing to an "entity":
- `int32_t uid; std::string unit, name; Kind kind;`
- **`vec3 pos, rot`**: world frame, set once at introduce as `intro.position + unit offset` and the intro rotation (Euler radians).
- `Shape shape` (Volume / Plane), `camera` commands.
- `vec3 offset`: displacement of a fallen or carried body.
- `glm::mat4 body`: model-space rigid motion (doors, hinges, joints, loose bodies, spline).
- `std::vector<glm::mat4> animPose`.
- `std::optional<Spline> spline` (`offset` = unit offset), `std::optional<Joint> joint`, `std::optional<Graph> graph`.
- `hidden`, `dead`, `loose`, `state`, `t`, `placedIn`, `script` (VM instance), `links`.

The world frame of an object is `World::objectFrame(o)` = `translate(o.offset) * introModel(o) * o.body`, with anchors followed (`Objects.cpp:71-100`).

### a6. Triggers, markers, lights, sound, water: where each lives

| original concept | runtime representation | where |
|---|---|---|
| trigger volumes / planes | `script::Object` kind Volume / Plane with `Shape` from intro data; `inside(shape, pos, rot, p)` | `Script.hpp:150-175`, `Runtime::debugLines` draws them |
| sound volumes | `script::Object` kind Volume (`soundvolume` name); reverb / music through script natives | `Script.cpp:108`, `src/app/game/Sound.*` |
| markers (objectId 0xFFFA, or any intro's +0x52) | `UnitData::markers{uid, marker, pos}`; not Objects | `Game.hpp:1162` |
| checkpoints | `UnitData::checkpoints` | `Stream.cpp:327` |
| water volumes | `collision::Markup` type 10 in `CollisionMesh::markup` (AABB, yaw, waves, flow markers) via `findWater`; runtime levels via `World::bindWater` / `applyWaterState` | `src/game/World.cpp:2219`, `Stream.cpp:654` |
| lights | `scene::Environment::lights` (from unit data `+0x00`), copied per unit into the composed scene with offset; enable state `World::lightEnabled(unit, lightId)`; index = record order | `Formats.hpp:300`, `main.cpp:1123` |
| object lights (torches) | `formats::objectLights(drm)`; drawn as `EffectsView::fixtures` | `Formats.hpp:304` |
| sound emitters on objects | fx `SoundSlot` / effect lists per object (`src/fx/Fx.hpp:319`), owner = uid | fx system |
| portals | `formats::Portal` in `UnitData::portals` | `Stream.cpp:294` |
| camera splines / records | `UnitData::cameraSplines`, `CollisionMesh::cameraRecords` | |
| nav meshes | `Unit::navGraphs` / `navLinks` (enemies) | |
| IMF / terrain | render meshes only (`" @imf"`, untagged terrain) plus collision terrain groups | `Scene.cpp:280-298` |

### a7. Resources: loading and references

- **Render scene per unit:** `formats::loadLevelScene(bigfile, "pc-w\\<unit>.drm")` (`src/formats/Scene.cpp:256`) loads:
  - the unit DRM and its streamgroup DRMs (terrain plus IMF models);
  - for every intro, the object DRM `pc-w\<name>.drm` (cached per call in `Drms`);
  - materials (`decodeMaterial`, shaders by hash), textures (`decodeTexture`; ids = cdc section ids, "unique across DRMs").
  - Output: `scene::SceneData{meshes, textures, skeletons, materials, shaders, environment, warnings}` (`src/scene/Assets.hpp:297`).
- **Mesh and texture identity:** `uint64_t key` from `scene::assignKeys` (process-unique). ou-game keeps keyed meshes resident across rebuilds (`StreamedScene`, `main.cpp:1043-1085`). Textures and materials are deduped by cdc section id; shaders by hash.
- **Per-object caches are spread across systems:**
  - `World::objectPhysics(name)` (`Objects.cpp:39`, a `shared_ptr` cache by name);
  - `script::Runtime::animSets_[name]` (skeleton plus clips);
  - `AnimLibrary` (Lara);
  - ou-game `EnemyMeshes::type(bf, name)`.
  - There is no global asset manager; each consumer re-reads `pc-w\<name>.drm` from the bigfile.
- **"DTP id"** = section id of a DtpData section, within one DRM. Section ids are global per resource type in practice (textures and materials are assumed unique across DRMs).

### a8. How transforms reach rendering and physics each frame

**Rendering** (ou-game, `src/app/game/main.cpp`):

1. `StreamedScene` rebuild (when `World::unitsVersion`, `bornVersion`, `visibilityVersion` or others change; `main.cpp:1029-1160`).
   - Composes every loaded unit's `SceneData` (unit frame) and **adds the unit offset to `MeshData::transform[12..14]`**.
   - Drops enemy intros (drawn by `EnemyMeshes`), `hidden` script objects, bikes, and dormant meshes not yet `introduced`.
   - Then `Renderer::upload(scene)` (plus `uploadPart` per unit).
2. **The renderer has no per-mesh transform setter** (`src/render/Renderer.hpp:357-372`). The API is only:
   - `upload`
   - `uploadPart` / `releasePart`
   - `updateVertices(size_t meshIndex, std::span<const scene::Vertex>)`
   - `FrameOptions::meshOpacity`
3. Moving objects: `ScriptedMeshes::pose(rt, scene, r, tick, alpha)` (`main.cpp:503`) takes `Runtime::pose(o)` (the model-space palette: `o.body`, `o.offset` projected into model space, clips). It CPU-skins the bind vertices (`anim::skinVertices`) and calls `updateVertices`, so the mesh transform stays the original intro matrix.
   - Uber sections: `poseSections`.
   - Hiding: collapse every vertex to one point.
   - Each re-upload also rebuilds the RT BLAS (comment `main.cpp:501`).

**Physics and collision** (`src/game/Objects.cpp`):

1. `World::syncObjects()` (`Objects.cpp:1962`) runs when the object count, the dynamics count, late colliders or anchors change.
   - Clears `col_.dynamics` and `colliders_`.
   - For each colliding `script::Object` (doors, switches, uber, spline, plates, anchored riders, jaws), it pushes `collision::Dynamic{uid, shape, introModel(o) * segment}` and caches `colliders_[i] = {uid, seg, hinge, intro, frame, section}`.
   - Jolt hinge bodies are created with `physics_.addBody` / `addHinge`.
   - **Scriptless props get no collider** [I: only terrain and breakables collide for them; the original builds HInfo collision per instance].
2. Each tick, `World::poseColliders()` (`Objects.cpp:2216`) sets `col_.dynamics[i].transform = c.intro * model * c.frame`. Here `model` comes from the Jolt hinge body, jaws, the uber joint or `Runtime::pose`, and the result is written back with `script_.setBody(uid, model)`.
3. Jolt (`physics::Scene`, `src/physics/Physics.hpp:296`):
   - `setTerrain` gives one static mesh per resident unit.
   - `setColliders(dynamics)` gives kinematic copies.
   - `setLoose`, `setJoints` and `setJoints3` simulate bodies.
   - Results flow back to `Object::offset` / `body`.
4. Lara rides `col_.dynamics[under].transform` deltas (`tickObjects`).

**Which copy is authoritative.**
- For script objects: `Object.pos` / `.rot` (frozen intro), times `offset` and `body` (dynamic).
- Collision uses its own cached `colliders_[i].intro`, refreshed only on `syncObjects`.
- Render uses its own baked `MeshData::transform` (intro + unit offset), refreshed only on a scene rebuild.
- **Three copies of the base transform exist, and none listens to the others.**
- For terrain and IMF: the DRM is the only source; nothing at runtime moves them.

### a9. Save format

`save::SaveGame` (`src/save/Save.hpp:28-68`; `docs/SAVES.md`). The file is `"OUSAVE <ver=3> <crc32> <len>\n"` followed by a JSON body; writes are atomic with a `.bak` copy.

It serializes:
- the unit Lara is in, and her full controller state;
- camera and runtime;
- `checkpoint{unit, id}` plus `checkpointSave`;
- `collected` / `born` (sets of uids);
- `script` (`Runtime::serialize`: per-uid object state, threads, born / dormant, `away`, object order);
- `enemies`, `vehicles`, `combat`;
- `objects`: uber sections, joints, links, watches, held / stowed, physics `Scene::save` hex blob in body-id order;
- `reveal`.

**It never saves instance placement or the set of placed instances.** On load, `apply` → `enterUnit` rebuilds everything from the DRM, then overlays the per-uid runtime state. `stateHash` / `stateParts` (`Game.hpp:1440`) digest the simulation for bit-identity tests.

---

## (b) Existing APIs an editor can reuse

**Data access (read-only):**
- `cdc::BigfileSet::read(std::string_view) -> optional<vector<uint8_t>>`
- `cdc::parseDrm(vector<uint8_t>) -> Drm`
- `cdc::sectionPointers(const Drm&, uint32_t)`
- `formats::Unit formats::parseUnit(const cdc::Drm&)`: full intro, IMF, portal, light and nav lists.
- `std::map<uint16_t, std::string> formats::parseObjectList(std::string_view)`
- `void formats::introMatrix(const Intro&, float out[16])`, `bool dormant(const Intro&)`, `bool introHidden(const Intro&)`, `Intro::scaled()`
- `std::vector<uint32_t> formats::objectRenderModels(const cdc::Drm&)`, `uint32_t objectFlags(const cdc::Drm&)`
- `scene::SceneData formats::loadDrmScene(bf, "pc-w\\<obj>.drm")`: a single object's meshes, usable for spawning and previews.
- `scene::SceneData formats::loadLevelScene(bf, unitPath)`
- `std::optional<script::Shape> script::parseShape(const cdc::Drm&, const cdc::Pointer&, bool plane)`; `script::inside` / `crosses`.
- `std::vector<collision::Markup> game::findWater(bf, drm)`.
- `physics::loadObjectPhysics(drm)` (via `World::objectPhysics(name)`).

**Runtime world:**
- `const std::vector<LoadedUnit>& World::units() const`, `uint64_t unitsVersion() const`, `const LoadedUnit& currentUnit() const`
- `void World::enterUnit(const std::string&, std::optional<Spawn>, int32_t checkpointId = 0)`: teleport or level load.
- `script::Runtime& World::script()`:
  - `const std::vector<Object>& objects() const`, `const Object* find(int32_t) const`, `bool born(int32_t) const`
  - `void addObject(Object, bool start = true)`
  - `void setBody(int32_t uid, const glm::mat4&)`, `void setAnimPose(...)`
  - `debugLines()` (trigger shape gizmos)
  - `serialize()` / `restore()`
- `std::optional<vec3> World::objectOrigin(int32_t uid) const`
- `glm::mat4 World::objectFrame(const script::Object&, int depth)` (private today)
- `const collision::CollisionMesh& World::collision() const` (dynamics with `id` = uid)
- `raycast` / `playerRay`, useful for picking: a hit returns `dynamic` → uid. Terrain picking also works through `Hit::face`.
- `CollisionMesh::setTerrainGroupEnabled(modelIndex, bool)`
- `const physics::Scene& World::physics() const`
- `ai::Enemies& World::enemies()`: `all()`.
- `World::breakablePieces()`, `bikes()`, `grappleTargetNow(uid)`, `uberSectionBody/Model/Pose`.
- `World::stateHash()`, `stateParts()`: a regression check that an edit-free session is unchanged.
- `World::serializeCheckpoint()`, `save::capture` / `apply`.

**Render side (ou-game):**
- `StreamedScene` (`main.cpp:894`): per-unit cache plus key-preserving rebuild.
- `ScriptedMeshes::index` / `pose` / `hide`: a uid → mesh-index map already exists.
- `Renderer::updateVertices(meshIndex, verts)`, `uploadPart` / `releasePart`.
- `FrameOptions::meshOpacity` (selection highlight / fade).
- `appendEnemyLines` / `Runtime::debugLines` → `render::DebugLine`: an existing debug-line path for gizmos and volume wireframes.

---

## (c) What is missing for editor inspection and editing

1. **Unified instance index.** Nothing enumerates "every placed thing in unit X". An editor needs a read-only view joining:
   - `Unit::intros` (incl. markers, props, dormant and hidden ones), keyed `(unit, uniqueId)`;
   - `Unit::imfs`, keyed `(unit, imfIndex)`: no native id;
   - lights, keyed `(unit, lightIndex)`;
   - portals, keyed `(unit, portalIndex)`;
   - water markup (uid);
   - and the runtime stores (script Object, Enemy, breakable, bike, uber).
   - It must re-parse via `UnitData::drm` (kept) instead of adding a parallel loader.
2. **Runtime transform edit path.** No `setIntroTransform(uid, pos, rot, scale)` exists.
   - Script Objects: `pos` / `rot` are public fields but only mutable through private `findMut`; collision caches `colliders_[i].intro`.
   - The minimum is a `Runtime::setPlacement(uid, pos, rot)` plus forcing `World::syncObjects()`. Today it only re-runs on count changes; a version counter is needed.
   - Spline objects carry `Spline::offset`.
   - Hinge bodies (`physics_.addBody(mp, intro)`) must be rebuilt: `clearHinges` + resync, keeping angles (already done for streaming).
   - Loose bodies are keyed in `setLoose`; a moved one needs a remove-and-re-add.
3. **Render transform update.**
   - **Option A (no renderer change):** move the mesh by `updateVertices` with a delta palette, like `ScriptedMeshes::pose`. Works for script objects. Plain props have no Object, so it would need its own path. It costs CPU skinning plus a BLAS rebuild per edit, which is fine for interactive edits.
   - **Option B:** add `Renderer::setMeshTransform(meshIndex, mat4)` to GL and Vulkan, plus a TLAS instance update. Cleaner, but it touches protected rendering code.
   - **Option C:** patch `MeshData::transform` in the cached unit `SceneData` and force a `StreamedScene` rebuild. Simplest, and keys keep the GPU buffers resident, but the full re-upload makes it slow.
   - Unit scenes are `shared_ptr<const SceneData>`, so edits require copy-on-write.
4. **Physics for scriptless props.** They have no collision today [I], so moving a prop changes only visuals. Adding real collision for them would change gameplay (it is a fidelity question, not an editor one). The editor should either show that a prop has no collider, or treat terrain-group collision as static.
5. **Create / duplicate / delete.**
   - Need a uid allocator that cannot clash with retail ids (< 20000) or `kBornUidBit` ids. For example, reserve bit 0x10000000 for editor instances and check `isBornUid`.
   - Create = synthesize a `formats::Intro`, then feed it through the same paths: `Runtime::introduce` (private), `loadLevelScene`'s object placement (`place()` is in an anonymous namespace), and the `loadUnitData` classification.
   - **Delete must be a tombstone, not an erase.** A scripted delete exists as `Object::dead` / `hidden`. Render hiding exists (`hiddenIntros` filter on rebuild, `ScriptedMeshes::hide`). Gameplay lists (pickups, grapples, checkpoints, markers) also need filtering.
   - Uids referenced by scripts (instanceref `PUSHSA` targets, `functionTargets`) break silently when deleted; warn using `functionTargets` / `Object::links`.
6. **Override layer, keyed by original ids.**
   - Proposed: `editor/overrides/<unit>.json` (never in the game directory) with `{uid: {pos, rot, scale, deleted, objectId?, props}}`, `{imf: {index: ...}}`, `{light: {index: ...}}` and `{added: [Intro...]}`.
   - Apply it once at the parse layer, right after `formats::parseUnit`. All four consumers call `parseUnit` independently:
     - `game::loadUnitData` (`Stream.cpp:283`)
     - `formats::loadLevelScene` (`Scene.cpp:262`)
     - `script::Runtime::addUnit` (`Script.cpp:695`)
     - `game::findWater` (`World.cpp:2220`)
     - plus `birthIntros` and the enemies' `setUnits`.
   - A single hook is needed. Options: an overridable `parseUnit` wrapper (for example `formats::Unit applyOverrides(Unit, unitName)`), or a process-wide override registry consulted inside `parseUnit`. Otherwise copies drift.
   - IMF and lights have no stable ids beyond record index. Indices are stable because the data is read-only, but the override file should also store the original values to detect a mismatch.
7. **Picking and inspection data.**
   - Mesh → uid is only the parsed `origin` string. A per-mesh `int32_t uid` / kind field on `MeshData` would avoid `rfind` parsing.
   - Terrain → group id: `Hit::face` → `faces[face]` → group is available in collision, not in render meshes.
8. **Persisting edits vs saves.** Saves assume intro placement comes from the DRM. With overrides active, a save must record which override set (hash) it ran with. Otherwise a save made in an edited level loads with different collision or positions.

---

## (d) Risks: what must not break

- **Determinism and replays.** About 70 `game_replay_*` cases plus `stateHash` and `StreamReal.SaveContinuesBitIdentically`.
  - The editor must be strictly opt-in. With an empty override set, the data path must stay byte-identical: no change to object order in `Runtime::objects_` (saved as "order"), Jolt body creation order (the physics save blob is in body-id order), or `syncObjects` order.
- **Uid as a universal key:** fx owners, enemies, uber maps, `collected` / `born`, save JSON, script instancerefs, `chapterLinks`, cinematics, water flow markers (via the `+0x52` marker id, not the uid). Reassigning or reusing uids corrupts all of these.
- **Frames:**
  - Intros, IMF and lights are in the render-terrain (unit) frame.
  - Portals, collision and spline positions are relative to `Level+0x80` (`MultiSpline::origin`, `RainMap::origin`, `sunOrigin`).
  - World = unit + `LoadedUnit::offset`, which changes as streaming re-centres.
  - Edits must be stored in the unit frame, never the world frame.
- **Euler convention:** `R = Rx·Ry·Rz`, column-vector form, radians. The intro has a second rotation copy at `+0x20` (ignored). Lara's yaw convention is `rotation.z - π/2` (`Stream.cpp:327`).
- **Uber objects:** the intro mesh is hidden and its sections are separate meshes and colliders (`" @section"`). Moving an uber intro must move all its sections, hinges and joint bodies (`uberJointPose`, `c.intro` per section collider).
- **Anchored riders:** objects follow a host's HInfo marker (`objectFrame` recursion). Moving a host moves its riders; moving a rider directly is overwritten each tick.
- **Dormant and born instances:** they exist only after Birth; `" @dormant"` meshes are filtered by `introduced()`.
- **Async streaming:** `UnitData` and `SceneData` are built on a worker thread (`UnitStreamer`). Overrides must be immutable and thread-safe when applied in `parseUnit`.
- **Protected systems:** SDL3, Jolt, the water shaders and RT AO must not be replaced (see `docs/audit/PROTECTED_SYSTEMS.md`). A renderer transform API change touches GL, Vulkan and the RT BLAS / TLAS.
- **Read-only game data:** never write into `/mnt/1st4TB/Tomb Raider Underworld`. The DRM writers exist; any "bake" output must go elsewhere.
- **User saves and config:** editor test runs must use absolute scratch XDG dirs (see memory: saves were clobbered before).
- **Performance:** `updateVertices` re-skins on the main thread and rebuilds the BLAS (`main.cpp:501`). Per-frame drag edits should be throttled, or should use a transform API instead.

What I did not check: the internals of `Runtime::setUnits` and `restore` ordering (save order rules), `ai::Enemies` placement fields, the fx `Emitter` / `SoundSlot` mapping from intros, and the private `place()` in `Scene.cpp`. Risk: the claim that scriptless props have no collision is an inference from `introduce` + `syncObjects` and should be confirmed in a run.
