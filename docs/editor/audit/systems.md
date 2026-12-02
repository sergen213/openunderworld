# OpenUnderworld — gameplay & simulation systems audit (Phase 0, editor hook-in)

Scope: src/physics, src/anim, src/game (Player/Chart/Camera/World/Objects), src/audio, src/script, src/fx, src/cine, src/game/ai, plus the app loop in src/app/game. Read-only. Paths relative to repo root.

---

## 0. The one thing to know

Every system hangs off **`ou::game::World`** (`src/game/Game.hpp:1258`). It is a non-copyable monolith (`World(const World&) = delete`, `Game.hpp:1270`). It owns:

| Member (private) | Type | Notes |
|---|---|---|
| `player_` | `game::Player` | Lara's own controller; NOT Jolt |
| `script_` | `script::Runtime` | triggers, switches, doors, uber objects, VM threads |
| `physics_` | `physics::Scene` | Jolt wrapper |
| `enemies_` | `ai::Enemies` | `Game.hpp:2056` |
| `cam_`, `orbit_`, `splineCam_` | camera state | Camera.cpp |
| `col_` | `collision::CollisionMesh` | merged units + `dynamics` |
| `units_` | `std::vector<LoadedUnit>` | streaming |

**The app owns everything else**, in `src/app/game/main.cpp` (~4400 lines; much of it the `main()` body):
- `fx::System` inside `struct EffectsView` (`main.cpp:1209`).
- `audio::Mixer`, `GameSound` (`src/app/game/Sound.hpp`), `MusicPlayer`.
- Cinematic playback (`app/game/Cinematic.hpp`).
- HUD/UI.
- `engine::FrameClock`.

An editor will need to lift the loop body (`main.cpp:3477-3720`) into a reusable "GameSession" step function. Today that code is inline.

---

## 1. Timing, pause, step, time scale

### (a) How it works now

**Fixed step.**
- `game::kTickSeconds = 1.0/60.0` (`Game.hpp:49`).
- `engine::FrameClock` (`src/engine/FrameClock.hpp`):
  - `int advance(double realDelta)` returns the ticks due, capped at 8 per frame (the excess is dropped).
  - `double alpha()` gives render interpolation.
  - Also `ticks()` and `droppedFrames()`.
- Loop (`main.cpp:3378`, `3477`): `for (int n = clock.advance(dt); n > 0; --n) { ... world->tick(a); ... }`.
- Rule (PROTECTED_SYSTEMS.md:78-86): nothing gameplay-relevant may read frame time or the rendered camera. The `fx` camera gate deliberately uses the tick camera (`main.cpp:3613-3615`).

**Pause.**
- While a menu is open (`menus.screen() != None`) the loop `continue`s before `world->tick` (`main.cpp:3518-3529`). So pause = simply not calling `World::tick`.
- Audio: `Mixer::setWorldPaused(bool)` (`Mixer.hpp`) holds world voices on the Sfx and Music buses; the Voice bus plays on. Called at `main.cpp:3506`.
- The mixer still renders while paused (`main.cpp:3510-3517`).

**Single-step.** Call `World::tick(Actions{})` once. Then call, in order: `fx::System::tick`, `GameSound::tick`, `chartShadow->tick` (see loop order, `main.cpp:3573-3706`).

**Time scale (in-game).**
- `World::setTimeScale(bool world, float target, float seconds)` (`Game.hpp:1671`) ramps `CombatState::timeScale` / `worldScale` (`Combat.hpp:379-387`).
- In `World::tick` (`World.cpp:628-633`):
  - `dt = real * timeScale` is Lara's step.
  - `wdt = dt * worldScale` is the world's step.
  - The camera and the input clocks keep real time.
- The script receives `script_.setTimeScale(timeScale*worldScale)` (`World.cpp:789`).
- This is the gameplay adrenaline / script slow-mo. It is saved in `serializeCombat` (`Combat.cpp:938`).
- **For an editor "play at 0.25x"**, prefer running fewer `World::tick` calls per wall second: scale the `dt` fed to `FrameClock::advance`. Do not touch `CombatState`; it is gameplay state and saved.
- `World::tickTimes {scriptMs, physicsMs, playerMs}` is a free CPU profiler (`Game.hpp:1272`).

### (b) Reusable APIs
```cpp
int  engine::FrameClock::advance(double realDeltaSeconds);
double engine::FrameClock::alpha() const;
void World::tick(const Actions& a);              // one kTickSeconds step
uint64_t World::ticks() const; void World::setTicks(uint64_t);
void World::freezeEnemies(bool);                 // AI not ticked (replay harness)
void World::setTimeScale(bool world, float target, float seconds);
void audio::Mixer::setWorldPaused(bool); void audio::Mixer::stopWorld(float fade=0);
```

### (c) Missing
- No session object: the tick order lives in `main()`.
- No API to pause only subsystems, except `freezeEnemies`.
- `fx::System::tick` and `GameSound::tick` are not inside `World::tick`, so an editor must replicate the order.

### (d) Risks
- Determinism tests depend on tick order and fixed-step independence:
  - `Game.SimulationIndependentOfRenderRate`
  - `game_render_rate_smoke`
  - `Physics.DeterministicAcrossRenderRates`
  - the 70 replays
- Never read wall time or editor camera inside a tick.

---

## 2. Physics (Jolt) — `src/physics`

### (a) How it works now

**Build.** Jolt 5.6.0, `CROSS_PLATFORM_DETERMINISTIC`, single-threaded, **linked PRIVATE**: only `Physics.cpp` includes Jolt (PROTECTED_SYSTEMS.md:90).

**`physics::Scene` is a PIMPL** (`Physics.hpp:296`, `struct Impl` in `Physics.cpp:~519`; `JPH::PhysicsSystem sys` at `Physics.cpp:524`).

**Object layers** (`Physics.cpp:354`): `kLayerJoint, kLayerSolid, kLayerLoose, kLayerVehicle, kLayerPlate, kLayerLara, kLayerHeavy, kLayerRope`. There are 2 broadphase layers (0 = static solid, 1 = moving) (`Physics.cpp:644-651`).

**Immediate-mode, keyed sync.** Each tick `World::stepPhysics` (`Objects.cpp:2848`) re-passes the full entity lists. A key not passed is dropped; a new key is created.
- `setJoints(vector<pair<uint64_t, Joint1*>>, links)`, key = `uint64(uid)<<32 | jointIndex` (`Objects.cpp:2874`).
- `setJoints3`, `setLoose(span<Loose{int32 id, ObjectPhysics*, model, rail, vel, angVel, hang}>)`.
- `setRagdolls`, `setVehicles`, `setPlates`, `setRopeBends`.
- `setTerrain(units)`, `setColliders(span<collision::Dynamic>)`.
- `setCharacter(Character*)`: Lara's push proxy only.
- `setWater`.
- `step(dt)`.
- `x` / `v` are written back into the caller's `Joint1` / `Joint3` structs.

**Hinge doors are index-based:** `addBody` / `addHinge`, `bodies` / `hinges` vectors, `angle()` / `setAngle()`.

**Lara is not in Jolt.** Her capsule sweep is `collision::CollisionMesh` (`src/collision/Collision.hpp:173`, BVH). Jolt `CharacterVirtual` was tried and rejected (PROTECTED_SYSTEMS.md:101). Camera, rope and bike probes use the CollisionMesh too.

**Game object ↔ body mapping.**
- Everything is keyed by the **intro unique id (int32 uid)**.
- `collision::Dynamic{int32 id /*uid*/, shared_ptr<CollisionMesh> shape, mat4 transform}` (`Collision.hpp:167`) lives in `World::collision().dynamics`.
- A `Hit` reports `dynamic` = index into `dynamics` (`Collision.hpp:~163`).
- Script objects get their pose back via `Runtime::setBody(uid, mat4)` and `setAnimPose`.
- Uber joints are found through `World::uberJoint(uid, joint)` and `uberJoint3(uid, joint)`.

**Debug draw.** **None.**
- `#ifdef JPH_DEBUG_RENDERER void DrawConstraint(JPH::DebugRenderer*) const override {}` (`Physics.cpp:427-428`) is just an override stub for a custom constraint.
- No `DebugRenderer` implementation exists, and it is not known whether Jolt is built with `JPH_DEBUG_RENDERER`.
- The only physics visualization is the app's `--show-collision` wireframe of the `CollisionMesh` (`main.cpp:595 collisionLines`), which does not include Jolt shapes.

**Save / restore.**
- `std::string Scene::save() const` and `bool Scene::restore(string_view)` (`Physics.hpp:440-446`) record body IDs by entity, constraint zeros and Jolt `SaveState`.
- The recorded state is applied on the next `step()` (`Physics.cpp:940`) after the caller re-creates the same entities.
- It is hex-embedded in `World::serializeObjects` (`Objects.cpp:348`, `449`).
- Verified bit-exact by `Physics.SavedSceneContinuesBitIdentically`.

### (b) Reusable APIs (inspection)
```cpp
const physics::Scene& World::physics() const;
std::vector<physics::Body> Scene::bodies;            // hinge bodies: pos, rot, vel, angVel, invMass, com
std::optional<mat4> Scene::loose(int32_t id) const;
std::optional<VehicleState> Scene::vehicle(int32_t id) const;
std::optional<RagdollPose> Scene::ragdoll(int32_t id) const;   // frames + asleep
std::vector<RagdollJoint> Scene::ragdollJoints(int32_t id) const;
uint32_t Scene::bodyCount() const; uint32_t Scene::activeBodyCount() const;
void Scene::castSegments(span<const Segment>, span<optional<SegmentHit>>, uint8_t mask) const; // no state change
std::shared_ptr<const SegmentCaster> Scene::segmentCaster(uint8_t mask) const;  // thread-safe frozen query (picking!)
const physics::Joint1* World::uberJoint(int32_t uid, int32_t joint) const;
const physics::Joint3* World::uberJoint3(int32_t uid, int32_t joint) const;
const physics::Joint3* World::slide(int32_t uid) const;
std::optional<vec3> World::objectOrigin(int32_t uid) const;
const std::vector<JointSound>& World::jointSounds() const;
physics::ObjectPhysics physics::loadObjectPhysics(const cdc::Drm&, uint32_t model);  // prims, markers, engagements, markup, features
std::shared_ptr<const collision::CollisionMesh> physics::solidShape(const ObjectPhysics&, int segment);
physics::MassProps physics::massProps(const ObjectPhysics&);
// collision queries (editor picking against level + dynamics):
std::optional<Hit> CollisionMesh::raycast(vec3 o, vec3 dir, float maxDist, uint8_t mask = kSolidMask) const;
sweepSphere / sweepCapsule / closestPoint / overlapCapsule / groundProbe
```

**Mutation (gameplay-level):** `World::blast(at, ExplosionRecord)`, `uberShot(uid, dir)`, `impulseObject`, `damageObject`, `breakBreakable`, `Scene::knock(id, vel, at)`, `Scene::blast`. They all go through game rules.

### (c) Missing for an editor
- No Jolt debug renderer: shapes, contacts, constraints, AABBs, sleep state.
  - Cheapest path: add a `Scene::debugLines(std::vector<...>&) const` inside `Physics.cpp`. It would walk `sys.GetBodies()` and emit `render::DebugLine`s from shape bounds or triangles. This keeps Jolt PRIVATE.
  - The alternative is enabling `JPH_DEBUG_RENDERER` and implementing `JPH::DebugRenderer` (heavier; touches the CMake pin).
- No per-body enumeration API mapping Jolt `BodyID` → (kind, key). `Impl` has the maps; it would need a public `struct BodyInfo{kind,key,layer,pos,rot,vel,asleep}` list.
- Body state cannot be edited directly (teleport / set velocity) outside the keyed `set*` calls. In-editor moves must go through the game-side state (intro pose, `Joint1::x`), which the next `stepPhysics` re-syncs.
- The CollisionMesh has no draw of `dynamics` posed in the world beyond `collisionLines` (check whether it includes dynamics).

### (d) Risks
- Jolt determinism and the save format: adding bodies (e.g. editor gizmo bodies) to `sys` changes BodyIDs and breaks `restore`. Never add editor bodies to the game `Scene`; use `castSegments` / `SegmentCaster` or `CollisionMesh` queries for picking.
- The `CROSS_PLATFORM_DETERMINISTIC` and single-thread settings must stay.
- Do not make Jolt public in the headers (only `Physics.cpp` may see it).

---

## 3. Animation — `src/anim`

### (a) How it works now

Pure, renderer-neutral library (`src/anim/Anim.hpp`):
- **Decoding:** `decodeSkeletons`, `decodeClip`, `animList`, `animPatterns`.
- **Sampling:** `sample(clip, skeleton, seconds, loop)`.
- **Pose math:** `worldMatrices(skeleton, local)`, `skinPalette`, `skinVertices`.
- **Blending:** `blend`, `blendPoses`, `layerBlendWeights` (port of tru.exe 0x437BA0), `mirrorPose`.
- **IK:** `solveTwoBone`, `rotateBoneModel`.
- **Hair:** `HairSim` (Verlet).

**`AnimController`** is a crossfading layer stack:
- `play(clip, blendSeconds, loop, rate, startTime, additive, mixClip, mix, mirror, partners, weights)`, `update(dt)`, `pose()`.
- `layerStates()` / `setLayers()` for saves.

**Who animates:**
- **Lara:** the World poses her in `updatePose`. The App reads `World::pose(alpha)` (model-space bone matrices, interpolated), `PlayerState::clip/clipTime/clipMix/blendClips/blendWeights/mirror`, `World::ik()`, `World::boneWorld(bone)`, and `flinchSection()` (an `AnimController`).
- **Enemies:** `Enemy::pose(alpha)`, `EnemyState::clip`, `clipStarts()`.
- **Script objects:**
  - `World::objectClips()` returns `{uid, object, clip, t, duration, loop, model, section}`.
  - `World::objectBones(uid, section)` gives posed segment frames.
  - `World::uberSectionPose(uid, section)`.
  - `script::Runtime::pose(const Object&)`.
  - `Object::graph` (anim-graph state, clip, t).

### (b) Reusable APIs
```cpp
std::vector<glm::mat4> World::pose(double alpha) const;          // Lara model-space bones
PlayerState World::interpolated(double alpha) const;             // root, yaw, clip ...
glm::mat4 Player::modelMatrix(vec3 pos, float yaw, float pitch, float roll) const;
std::optional<vec3> World::boneWorld(int bone) const;
const IkReport& World::ik() const;
std::vector<World::ObjectClip> World::objectClips() const;
std::vector<glm::mat4> World::objectBones(int32_t uid, int section = -1) const;
std::vector<glm::mat4> ai::Enemy::pose(double alpha) const;
const std::vector<AnimController::Layer>& AnimController::layerStates() const;
std::vector<LocalTransform> anim::sample(...); std::vector<mat4> anim::worldMatrices(...);
const AnimLibrary& World::anims() const;   // Lara clips by name
```

### (c) Missing
- No bone-name table API: skeletons are index-based (`scene::Skeleton`); names are probably absent in the data.
- No "scrub a clip on an actor" preview outside the simulation. You can build one from `anim::sample` + `worldMatrices` on a copy (the library is pure).
- Lara's `AnimController` internals are private (only `pose()` is exposed).

### (d) Risks
Pose functions are interpolation-sensitive (prev / current tick). Do not call `updatePose` from the editor; it is private and only `tick` runs it.

---

## 4. Player controller & chart — `Player.cpp`, `Traverse.cpp`, `Climb.cpp`, `Chart*`, `chart/`

### (a) API-level summary

**Legacy controller.**
- `game::Player` (`Game.hpp:647`): `tick(vec2 move, const Actions&, float dt)`, `spawn`, `restore(const PlayerState&)`, `state()`, `attachedMarkup()`, grapple, `use`, `act`, `launch`, `die`, `hitReact`.
- It is a big state machine. `enum class State` is at `Game.hpp:206`; `stateName(State)` is at `Game.hpp:236`.

**Chart drive.**
- `World::setPlayerDriver(PlayerDriver*)` (`Game.hpp:1247-1256`; `drive / save / load / cameraModeRequest`) replaces `Player::tick` with tru.exe's state chart port.
- The implementation is `chart::Shadow::driver()` (`Chart.hpp:693`).
- `chart::ChartRuntime` (`Chart.hpp:573`) exposes `state()`, `parent()`, `stateTime()`, `lastTransition()`, `queued()`, `pattern()`, `propInt/propFloat/propBool(id)`, `stats` (unported conds / actions), `snapshot()` / `restore()`, and `enter(ctx, state)` for forcing states.
- `chart::dump(...)` prints the chart as text.

**Input.** All control goes through `game::Actions` (`Game.hpp:52`). Replays use `InputScript` (`Game.hpp:2435`) and `World::pinStickYaw` / `pinCameraRows` / `pinCamera`.

### (b) Reusable
- **Inspection:** `World::player().state()`, `previous()`.
- **Teleport:** `World::restore(const PlayerState&, float camYaw, float camPitch)` replaces her state with no interpolation. A "drop Lara here" editor action can use it, or `Spawn` + `enterUnit`.
- **Chart:** `chart::Shadow::runtime()`.

### (c) Missing
- No setter for individual `PlayerState` fields beyond `restore()`.
- No public chart-state graph export beyond `dump`.

### (d) Risks
- Replays and the 70 Wine cases pin exact behaviour. Do not alter `Player::tick` / chart code for editor needs.
- Markup indices change on streaming (`Player::reindex`). Any editor reference to markup must use `(unit, local index)` via `World::markupOwner` / `markupIndex`.

---

## 5. Camera — `src/game/Camera.cpp`, World members

### (a) How it works now

**Modes:**
- An orbit camera (`orbit_`: mode, dist, triggers, overrides; tru.exe CameraManager port).
- Spline cameras (`splineCam_`, script-driven).
- A field camera.

**State:**
- `CameraState{position, target, yaw, pitch, up, fovDeg}` (`Game.hpp:1093`), read through `World::camera()`, `previousCamera()` and `interpolatedCamera(alpha)`.
- Introspection: `cameraMode()`, `cameraDistance()`, `cameraPivot()`, `cameraTriggerList()`, `cameraRecordVolume()`, `cameraOverride(bool pitch)`, `splineCameraActive()`, `cameraUnit()`.
- `World::cameraShake` / `rumble` (`Feedback.hpp`) are read only by the app.

**Free-camera precedent in the app:**
- `--camera x,y,z,tx,ty,tz,ux,uy,uz,fov` overrides the **render** camera only (`main.cpp:3618-3622`); gameplay still uses the world camera.
- A sonar-map fly camera exists: `sonarCam.fly(...)` (`main.cpp:3522`).

### (b) Reusable
The editor viewport camera should be a render-side `render::Camera` (as `--camera` does), never written into `World`. `cameraUnit()` matters for portal clipping (`app::unitClips`).

### (c) Missing
No API to detach / override the gameplay camera except the replay pins (`pinCamera`, `seedCamera`). Those are harness hooks and they change simulation (the stick reads against the camera yaw).

### (d) Risks
- The stick is camera-relative (`World::stickYaw`).
- The editor camera must not feed gameplay.
- Camera forces are tested for render-rate independence.

---

## 6. Script / event model — `src/script`

### (a) How it works now

**Data.** The scripts are the original cdc bytecode (SCMD) from DRM section type 8. Types, members, functions and vtables are decoded by `parseScriptType` (`docs/formats/SCRIPTS.md:28-63`). There is no per-level native event code (SCRIPTS.md:13).

**VM.** `script::vm` (`Vm.hpp`):
- `Program` holds `ScriptType`s.
- `Instance` holds `{uid, typeId, program, fields, strings, properties}`.
- `Machine` is one thread: `call(Instance&, int16 vt, args)`, `start(Instance&, const Function&)`, `tick(seconds)` (resumes SLEEP / WAIT), `save()` / `load()` JSON, `failure()`.
- Natives come in through the `Native` callback with `NativeContext{typeId, function, receiver, args, result, name, wait}`.

**Runtime.** `script::Runtime` (`Script.hpp:325`) holds `std::vector<Object>` keyed by uid. Each `Object` has:
- `kind`: Volume / Plane / Switch / Door / Scripted.
- `pos`, `rot`, `shape`, `camera` commands.
- `script` (`vm::Instance`), `machine` + `fibers` (threads).
- `state`, `t`, `inside`, `joint`, `graph` (AnimGraph), `spline`, `hidden`, `dead`.

**Events.**
- Engine callbacks are virtual slots: `kVtOnIn = 70`, `kVtOnOut = 71`, `kVtOnFirstIn = 72`, `kVtPlaneCross = 54`, `kVtSwitchUsed = 55` (`Script.hpp:143`); also vt 34 / 37 (multibody range enter / leave), vt 46 (grapple attached), vt 19 / 20 (graph).
- `EventKind{Enter, FirstIn, In, Out, Cross, Use, Activate, Start, Main, Checkpoint, CinematicEnd, PlayerMessage, Autosave, Wetness}` (`Script.hpp:172`).
- `Event{kind, source, target, tick}` is listed per tick in `Runtime::events()`.

**Signals.**
- Messages on channels: `sendMessage(channel, id, payload, sender)`, `channelId("mc_CinematicData")`.
- Uber commands: `World::sendUberCommand(uid, commandIndex)`.
- Stimuli to anim graphs: `graphHit`, `graphAccepts`.

**Natives.**
- A giant `strcmp(name, "<nativetype>") && nc.function == N` chain inside the native lambda of `Runtime::makeMachine` (`Script.cpp:1346+`).
- Outward hooks are `std::function` members: `MessageNative`, `HealthNative`, `SoundNative`, `ReverbNative`, `WeaponNative`, `CameraNative`, `TimeNative`, `AnchorAt`, `MultibodyNative`, `UberNative`, `TerrainNative`, `LightNative`, `MarkupNative`, `FeedbackNative`. World binds them.
- Outputs are pulled by the app each tick: `takeMovies()`, `takePopups()`, `takeMusicRequests()`, `takeTeleport()`.

**Tick order.** `Runtime::tick(TickInput{pos, interact, engagedUse, yaw})` (`Script.cpp:3003`). Queued `call(uid, vt, args)` runs at the start of the next tick.

### (b) Reusable APIs
```cpp
script::Runtime& World::script();
const std::vector<script::Object>& Runtime::objects() const;
const script::Object* Runtime::find(int32_t uid) const;
const std::vector<script::Event>& Runtime::events() const;       // last tick
const std::map<std::pair<int32_t,std::string>,size_t>& Runtime::failures() const;
std::function<void(int32_t src, int32_t dst, int16_t vt)> Runtime::onCall;   // trace every script->script call
void Runtime::call(int32_t uid, int16_t vt, std::vector<uint32_t> args = {});
void Runtime::sendMessage(uint32_t channel, uint32_t id, std::string payload = {}, int32_t sender = 0);
void Runtime::birth(int32_t uid); void Runtime::setHidden(int32_t, bool);
std::vector<std::pair<std::pair<vec3,vec3>,uint32_t>> Runtime::debugLines() const;  // volume/plane outlines
bool script::inside(const Shape&, vec3 pos, vec3 rot, vec3 p); bool script::crosses(...);
std::vector<int32_t> script::functionTargets(const ScriptType&, const Function&);  // instanceref links
const char* script::eventName(EventKind);
nlohmann::json Runtime::serialize() const; void Runtime::restore(const nlohmann::json&);
// VM-level
const char* vm::Program::nativeName(uint32_t); const Function* vm::Program::method(uint32_t typeId, int16_t vt);
nlohmann::json vm::Machine::save() const;
```

Intro links: `Object::links` (vt → targets) and instanceref members give the inter-object wiring. This is a ready-made graph for a level editor's "connections" view.

### (c) Missing / event-graph feasibility

**Could an event graph compile into the existing model?**
- **Compiling to SCMD bytecode:** technically possible. It would mean authoring new type-8 sections plus relocations into a DRM, i.e. writing game-data-shaped DRMs. Game data is read-only, so this needs an overlay / mod-DRM loader, which does not exist. Cost is high.
- **Realistic path:** an editor-side graph interpreter that:
  1. subscribes to `Runtime::events()` and `onCall`;
  2. evaluates nodes;
  3. acts via `Runtime::call`, `sendMessage`, `World::sendUberCommand`, `birth`, `setHidden`, `World::blast`, etc.

  It must run inside the fixed tick (after `script_.tick`) and serialize its own state alongside `Runtime::serialize`.

**Other gaps:**
- No symbol names for bytecode members / functions (16-bit symbol ids only).
- A native type-name table exists, but no per-native signature metadata. Natives are not reflectable (strcmp chain).
- No breakpoint / step hook in `vm::Machine`.
- `onCall` is the only trace hook.

### (d) Risks
- Save format (`docs/SAVES.md`) stores machine frames by `(owner type, function index, pc)`. Changing Program contents breaks old saves.
- The 70 replays plus the gate tests depend on exact dispatch order.

---

## 7. AI — `src/game/ai`

### (a)
- `ai::Enemies` (`Enemy.hpp:583`) is ticked by World after Lara. It holds `std::vector<unique_ptr<Enemy>>`, generators, nav meshes per layer, guard zones and a stash of streamed-out state.
- `Enemy` (`Enemy.hpp:439`, a `Damageable`) keeps its state in `EnemyState` (`Enemy.hpp:317`): mode, pos, clip, health, blowLanded, ragdoll, …
- Type data lives in `EnemyType` / `EnemyTuning` (senses, attacks, styles).

### (b)
```cpp
ai::Enemies& World::enemies();
const std::vector<std::unique_ptr<Enemy>>& Enemies::all() const;  uint64_t Enemies::version() const;
const EnemyState& Enemy::state() const; const EnemyState& Enemy::previous() const; const EnemyState& Enemy::start() const;
int32_t Enemy::uid() const; const EnemyType& Enemy::type() const; const Senses& Enemy::senses() const;
std::vector<glm::mat4> Enemy::pose(double alpha) const; EnemyState Enemy::interpolated(double) const;
std::vector<GuardZone> Enemy::zones; patrolPaths; const NavMesh* Enemy::nav;
const NavMesh* Enemies::navFor(const EnemyType&) const; NavMesh::route/path/locate/snap
const std::vector<Generator>& Enemies::generators() const;
Enemy& Enemies::add(type, uid, pos, yaw, spawning, tilt);    // spawning by hand ("" unit)
void Enemy::restore(const EnemyState&);
nlohmann::json Enemies::serialize() const; void Enemies::restore(const nlohmann::json&);
void World::freezeEnemies(bool);
std::string_view ai::modeName(Mode);
```
Debug: `--show-enemies` → `appendEnemyLines` (`main.cpp:4042`).

### (c)
- No NavMesh debug-line export (areas / links), though data is accessible via `NavMesh` internals (check visibility).
- No perception-cone viz API; `Senses` / `Cone` data is public, so it can be built editor-side.

### (d)
The RNG and tick order of enemies are part of replay determinism.

---

## 8. Audio — `src/audio`, `src/app/game/Sound.*`

### (a)
- `audio::Mixer` (`Mixer.hpp`) is an SDL3 software mixer:
  - Voices with `PlayParams{volume, pan, pitch, loop, bus, position, min/maxDistance, world, effects}`.
  - A `Listener`, buses `Sfx / Voice / Music`, reverb.
  - `setWorldPaused`, `stopWorld`, `activeVoices`.
- `audio::SoundPlayer` (`SoundPlex.hpp:141`) runs SoundPlex graphs: `start(plex, pos, vol, material, semitones, delay) → Handle`, `stop`, `active`, `busy`, `setParam`, `setPosition`, `update(seconds)`.
- **Emitters:**
  - Unit sfx markers: `SfxMarker{position(unit frame), id, sounds, triggers}`, `parseSfxMarkers(unitDrm)`, perimeter state machine `SfxMarkerTriggers`.
  - Script `sound` natives, animation-event sounds, SoundComponent slots, joint sounds (`World::jointSounds()`).
- Rolloff: tru.exe `rolloff()` with `kSoundMinDistance = 158`, `kSoundMaxDistance = 3160`. The listener sits halfway between the camera and Lara.
- **The glue `app::GameSound` is in the app** (`Sound.hpp`): `attach(world)` hooks script natives; `tick(world)` after `World::tick`; `reset()`, `resume()`; `record` + `started` give a per-tick list of started sounds, a ready event log.

### (b)
Sound-source viz can come from `parseSfxMarkers` and the trigger radii per loaded unit. The `GameSound::started` strings ("marker:<unit>:<id>:<sound>", "script:<owner>:<member>", …) are ideal for an editor audio log.

### (c)
- GameSound's per-unit `UnitSfx` is private. There is no accessor for active emitter instances with positions.
- Audio state is not saved (only script `AudioState` / music requests). PIE restore must call `GameSound::reset()` + `resume(world)` as the app does after a load (`main.cpp:2837-2857`).

### (d)
The Mixer runs on the SDL audio thread (mutex). An editor and the game must share one Mixer, or the editor must mute world voices when not playing.

---

## 9. Effects — `src/fx`

### (a)
- `fx::System` (`Fx.hpp:367`) runs emitters, particles, glows, ribbons, lightning bolts, lights, screen filters and fades. Everything is keyed by **owner** (uid).
- API:
  - Start: `startBirth(fx, world, owner)`, `startPointSet`.
  - Follow bones: `track(owner, world, bones)`.
  - Stop / move: `stopOwner`, `moveOwner`, `hasOwner`, `clear`.
  - Fades: `fade` / `fading` / `fadedOwners`.
  - Step: `tick(cameraPos)` = one 60 Hz tick.
  - Read: `lights(out)`, counts (`particleCount`, `emitterCount`, …), `checksum()`.
- Definitions: `fx::Library::get(objectName)` → `ObjectFx` (from object DRMs); `weather(...)`.
- Owned by the app (`EffectsView`, `main.cpp:1209`); driven by `effects.events(*world)`, which reads `World::objectClips()`, player clip events, etc.
- Precipitation and weather: `fx/Precip`, `fx/Weather`, `PrecipWorker` using `physics::Scene::SegmentCaster`.

### (b)
Counts and checksum exist for an editor stats panel. `ownerStopped` callback.

### (c)
- Not saved: PIE restore loses live effects. It must `clear()` and let births restart.
- No per-emitter inspection list (private `emitters_`).
- Not part of `World`, so a snapshot of World does not cover fx.

### (d)
`rand15()` is the tru.exe LCG; the order of `tick` matters for the checksum tests.

---

## 10. Cinematics — `src/cine`, `src/app/game/Cinematic.*`

### (a)
- `cine::` parses the `.mul` stream: `parseHeader`, `Decoder::next/values`, `scan` → frames / subtitles, `CameraPose`, `LightPose`, `Clock`, `depthOfField`.
- Playback: `app::playCinematic(name, CineView)` is **blocking**. It has its own render / event loop, renders through the renderer, and poses actors from channel values.
- Trigger: `World::onCinematic(cinematic, levelEnd)` callback, set by the app; unset = skipped. Afterwards World places Lara and bikes from the stream tails.

### (b)
`cine::Decoder` and `Header` are pure and reusable for an editor timeline scrubber: decode frames into channel arrays, map channels via `Instance::boneChannel`.

### (c)
No non-blocking per-frame player (scrub / pause inside the editor). Must refactor `playCinematic` into `begin / step(frame) / end`.

### (d)
Cinematic end positions and event order (`cinematicEvent`, `endCinematic`) feed scripts.

---

## 11. Snapshot / restore for Play-in-Editor (PIE)

### (a) What exists

**Full save.**
- `save::capture(const World&) → SaveGame` and `save::apply(const SaveGame&, World&)` (`Save.hpp`, `Save.cpp:362`).
- `apply` calls `World::enterUnit(...)`: a **unit reload** through the `UnitLoader`. That is synchronous unless async streaming is set (`onLoadWait`).
- Restore covers: player, controller, checkpoint, script, enemies, vehicles, combat, objects (uber state plus the **Jolt state**), runtime (camera lag, hair) and the chart (`PlayerDriver::load`).
- It is bit-exact for continuation (StreamReal.SaveContinuesBitIdentically; currently noted failing on 0.62.2 in memory notes — verify).

**In-memory checkpoint JSON.**
- `World::serializeCheckpoint()` and `restoreCheckpointSave(json)` (`Stream.cpp:518-555`).
- `serializeCheckpoint` excludes Lara's camera, hair and anim; `respawn()` also re-enters the unit.

**Pieces:** `serializeRuntime` / `restoreRuntime`, `serializeObjects` / `restoreObjects`, `serializeVehicles`, `serializeCombat`, `Runtime::serialize`, `Enemies::serialize`, `physics::Scene::save`, `HairSim::state`, `AnimController::layerStates`, `ChartRuntime::snapshot`.

**Verification:** `World::stateHash()` (FNV-1a over Lara, camera, bodies, objects, enemies) and `stateParts()` per subsystem. These are perfect for asserting "PIE stop restored the edit state".

### (c) Missing
- No in-place restore without `enterUnit`.
- `World` is not copyable, so two worlds side by side means two loads. An alternative is to construct a second `World` from the same loader for PIE; memory roughly doubles, but no reload of the edit world is needed.
- Not covered by any World snapshot: fx, GameSound / mixer voices, music, HUD.

### (d) Risks
- Save writes default to `$XDG_DATA_HOME/openunderworld/saves`. PIE must never use `writeFile` / `slotPath` defaults. Memory notes record that real user saves were clobbered before. Use in-memory `serialize` / `parse` only.
- Relative `XDG_*` falls back to real dirs.

---

## 12. Debug visualization summary

| Exists | Where |
|---|---|
| `render::DebugLine{a[3], b[3], color}` + `FrameOptions::debugLines` | `Renderer.hpp:26,237`; drawn by both GL and VK |
| Collision wireframe + markup | `main.cpp:595 collisionLines(CollisionMesh)`, `--show-collision` |
| Trigger volumes / planes | `Runtime::debugLines()` → `main.cpp:592`, `--show-triggers` |
| Enemies | `appendEnemyLines`, `--show-enemies` |
| Viewer (`src/app/viewer/main.cpp:48,346`) | `--show-collision` for a DRM |
| **Jolt bodies / constraints / contacts** | **none** |
| Nav mesh, sound emitters, fx bounds, engagement records, grapple features, camera trigger records | **none** (data accessible: `World::engagementCentres`, `grappleTarget`, `cameraTriggerList`, `ObjectPhysics::features`) |

Self-test probes (`src/app/game/SelfTest.*`, `engineState`) are another key/value inspection surface already wired to World.

---

## 13. Minimal editor hook plan (derived)

1. **Extract the tick loop** (`main.cpp:3477-3720`) into a `GameSession { World, EffectsView, GameSound, Mixer&, chart; void step(Actions); }`. ou-game and the editor both call it. This is the only safe way to keep tick order identical.
2. **Pause / step / speed:** do not call `step`; call it once; or scale the wall `dt` into `FrameClock`.
3. **Inspection:** read-only through the accessors listed in sections 2-9, keyed by uid. Add `Scene::debugLines()` / a body list inside `Physics.cpp`.
4. **PIE:** construct the PIE `World` fresh, or `save::capture` → in-memory string → `apply` on stop. Reset fx (`clear`) and audio (`reset` / `resume`). Check with `stateHash`.
5. **Events:** use `Runtime::events()` + `onCall` for an event log. A visual graph runs beside the runtime, calling `Runtime::call` / `sendMessage` / `sendUberCommand`. No bytecode emission.

## 14. Things that must not break
- Fixed 60 Hz step, render-rate independence, the 8-step cap (PROTECTED_SYSTEMS.md:78-86).
- Jolt determinism and save bit-exactness: no extra bodies in the game Scene; Jolt stays PRIVATE.
- Lara's custom controller: Jolt `CharacterVirtual` was rejected.
- Script save format (machine frames by function index / pc).
- Replays, Wine-chart cases and `stateHash`-based tests.
- User saves and config: editor / PIE must use absolute scratch XDG dirs or memory only.

Skipped / not checked: whether Jolt is built with `JPH_DEBUG_RENDERER`; `collisionLines` contents (dynamics included?); NavMesh member visibility; SelfTest probe list; `Camera.cpp` internals.
