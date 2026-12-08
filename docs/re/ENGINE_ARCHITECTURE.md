# Original engine architecture (tru.exe, cdc engine) and its Linux counterpart

This is a reconstruction of how the original Windows game is organised, one subsystem at a time. Each section
lists the key original functions, the data structures that are already established, any known state machines,
dependencies, the Linux implementation in `src/`, the fidelity status and open questions. It is assembled from
the function database ([FUNCTION_DATABASE.md](FUNCTION_DATABASE.md), `db/functions.tsv`, `db/citations.tsv`)
and from the existing documents it cites. It records no new mechanics. The closing table maps each original
system to its Linux implementation and the work still required.

Snapshot: repo v0.51.0 + audit commits (2026-11-16), GOG `tru.exe` 1.1.0.0 (build date string "Dec 16 2008
18:30:39", [STARTUP.md](STARTUP.md)).

## Evidence legend

| Tag | Meaning |
|---|---|
| **V** | Checked at instruction level against `objdump` of tru.exe during this audit ([FUNCTION_DATABASE.md](FUNCTION_DATABASE.md) "Verification sample") |
| **N-h / N-m / N-l** | Name in `tools/ghidra/names/tru_gog.csv` with confidence high / medium / low (the CSV header defines these) |
| **C** | Role taken from a repo citation: the citing doc or code comment marks it [O] (observed in the exe, data or a Wine trace). Not re-verified in this audit |
| **I** | Inference: an engine-structure reading by this document, or a citation marked [I] |

Fidelity per subsystem:

- **decoded**: the original behaviour and data are read from the exe or data, and the Linux code follows them.
- **reconstructed-approximation**: the structure is known, but the Linux code substitutes its own solver,
  middleware or heuristic, or follows only part of the original.
- **unknown**: not analysed.

All numbers are from `docs/re/db/summary.json` unless stated otherwise. 1 321 functions (615 926 bytes, 17.5 % of
non-library code) are cited from code or tests.

```
WinMain ─ Win32_GameMain ─┬─ archives (InitArchive / InitPatchArchive) ─ RESOLVE (DRM sections) ─ PCRenderDevice resources
                          ├─ window + D3D9 device (PCDeviceManager)
                          └─ MainG2 loop ─ MAIN_ProcessMainState ─ MAIN_PlayGame ─ GAMELOOP_Frame
                                 │                                   ├─ GAMELOOP_Process: INSTANCE_ProcessAll (objects, Lara, AI, scripts),
                                 │                                   │   PHYSICS_StepWorld (cdc multibody physics), camera, streaming
                                 │                                   ├─ STREAM_PollLoadQueue
                                 │                                   ├─ GAMELOOP_DrawFrame (PCScene_Draw ... Font_Flush)
                                 │                                   └─ GAMELOOP_UpdateTime
                                 └─ MainG2_PlatformUpdate: FMOD/streams, input, job sync, PumpWindowMessages
```
[I] The diagram combines the functions named in STARTUP.md and TIMING.md; only the MainG2 loop body is **V**.

---

## 1. Engine init and shutdown

Shutdown decoded 2026-11-16: [SHUTDOWN.md](SHUTDOWN.md) (MAIN_Shutdown 0x5DF930, ~76 calls in order; Win32_GameMain tail).

| Address | Name | Evidence |
|---|---|---|
| 0x818421 | entry (CRT `WinMainCRTStartup`) | N-h |
| 0x47A280 | WinMain | N-h |
| 0x479C80 | Win32_GameMain: `-setup/-config` parsing, archives, `TRUMUTEX`, window, render device, `MainG2` | N-h |
| 0x47B530 / 0x51FBB0 | ShowSetupDialogIfNeeded / PCSetupDialog_Run (launcher dialog over settings 0x890388 g_PCSettings) | N-m |
| 0x4790A0 / 0x478BC0 | CreateGameWindow (class `TOMBRAIDER8`) / MainWndProc | N-h |
| 0x478640 | Win32_InitRenderDevice (`g_pcDeviceManager` 0xAD75E4 vt+0) | N-m |
| 0x5DF390 | MainG2_InitEngine (build date log, RESOLVE_Init, section type 13 = PDAMap) | N-h |
| 0x5DEF70 | MAIN_DoMainInit | N-m |
| 0x5DF930 MAIN_Shutdown | called on `MainG2` exit (shutdown path) | V (call seen), role I |
| 0x596CB0 / 0x478B00 | ERROR_Fatal / MainG2_ErrorHandler | N-h / N-m |
| 0x4A21D0 / 0x4A2680 | CPUCount / cdc_JobChainImplWithThreads_StartSystem | N-m |

- Data: settings block 0x890388 g_PCSettings, language table 0x890428 g_LanguageTable ([STARTUP.md](STARTUP.md)); `mainTracker` 0xE7ED60,
  `gameTracker` 0xE7F088 (N-h/N-m).
- Linux: `src/app/game/main.cpp` (SDL3 window, Vulkan/GL device, config), `src/launcher/` (Qt launcher
  replacing the setup dialog), `src/config/`.
- Fidelity: **decoded** for the order of initialisation ([STARTUP.md](STARTUP.md)) and of shutdown (MAIN_Shutdown
  0x5DF930 MAIN_Shutdown, [SHUTDOWN.md](SHUTDOWN.md); its own Unknowns list the calls whose role is open); the Win32/D3D9 specifics
  are replaced by design.
- Open: the Media Center relaunch flag 0x9EEDCA g_RelaunchMediaCenter (the docs mark its meaning as inferred from its name); the job
  system's thread layout.

## 2. Main loop and timing

| Address | Name | Evidence |
|---|---|---|
| 0x5E0190 | MainG2: loop `MAIN_ProcessMainState(0xE7ED60 mainTracker, 0xE7F088 gameTracker)`; `STREAM_PollLoadQueue`; `MainG2_PlatformUpdate`; exits when 0xE7ED6C g_MainTrackerDone is set or the platform update returns false | **V** |
| 0x5E0090 / 0x5E0050 | MAIN_ProcessMainState (mainState switch 1..10) / MAIN_PlayGame | N-m / N-l |
| 0x5DFFE0 | GAMELOOP_Frame: Process → PollLoadQueue → DrawFrame → UpdateTime → frame counter +0x24 frameCounter | N-m |
| 0x5DFBE0 | GAMELOOP_Process | N-h |
| 0x5DA230 | GAMELOOP_UpdateTime: 6-frame moving average (ring 0xE7EE10 g_frameDeltaRing), clamp 66 666 µs, timeMult = dt / 33 333.33 × scale | **V** (average and clamp) |
| 0x597EE0 / 0x597E90 / 0x597F10 | TIMER_Init / TIMER_SampleMicroseconds (QPC × 10⁶ / QPF) / TIMER_GetTimeMicroseconds | N-h, 0x597E90 **V** |
| 0x47AFD0 | MainG2_PlatformUpdate (sound/stream dt = gameTracker+0x10C timeMultUnscaled / 30) | N-m |
| 0x5DDDF0 | MainG2_LoadingFrame (inside loading wait loops) | N-l |

- State machine: `mainTracker->mainState` (1 = play game; 2..10 other states, [STARTUP.md](STARTUP.md)). Frontend
  state 8 = "PlayNewGameMovie" 0x5DB110 Frontend_PlayNewGameMovie (C).
- Data: gameTracker timing fields +0xC8 variableTimestep / +0x100 timeMult / +0x10C / +0x120 frameRateLock / +0x148 timeScale and labels 0xE7F150..0xE7F1D0
  ([TIMING.md](TIMING.md)).
- Linux: `src/engine/FrameClock.hpp`, the `World::tick` 30 Hz fixed step in `src/game/World.cpp`, the loop in
  `src/app/game/main.cpp`.
- Fidelity: **decoded** (the timing model); the Linux build runs gameplay at a fixed 30 Hz, independent of the
  renderer (docs/GAMEPLAY.md), where the original uses a variable timeMult. That is a deliberate
  **reconstructed-approximation**.
- Open: mainState 2..10 handlers in full; the frame-rate lock (+0x120) behaviour under variable timestep.

## 3. Resource management and asset loading (bigfile, DRM, RESOLVE)

| Address | Name | Evidence |
|---|---|---|
| 0x473840 | InitArchive: spec mask 1, `ArchiveFileSystem_Open("BIGFILE.DAT")` | **V** |
| 0x478930 | InitPatchArchive (`PATCH.000` added in front) | N-h |
| 0x4730B0 / 0x4726E0 ArchiveFileSystem_FindEntry / 0x472670 ArchiveFileSystem_CalculateHash / 0x4725C0 ArchiveFileSystem_CRC32 | ArchiveFileSystem_Open / FindEntry (`(rec & mask) == mask`) / CalculateHash / CRC32 | N-h |
| 0x4737F0 / 0x472B50 / 0x472B60 | MultiFileSystem_ctor / GetFS / GetDiskFS | N-h |
| 0x49A900 Localization_SetLanguage | sets `1 << Language` on every archive | C |
| 0x552560 / 0x551FF0 / 0x54F1B0 | RESOLVE_Init / RESOLVE_InitSectionHandlers / RESOLVE_RegisterSectionHandler (table 0xC56FC8 g_sectionHandlers) | N-h / N-h / N-m |
| 0x552BF0 / 0x552FC0 ResolveDecompressor_Receiver_ReceiveData | ResolveDecompressor_ParseCdrm / Receiver_ReceiveData | N-m |
| 0x54EC60 | ResolveSection_ApplyRelocations | N-h |
| 0x477970 / 0x477990 / 0x54F430 | LOAD_UnitFileName / LOAD_StreamGroupFileName / LOAD_ImageFile | N-h / N-h / N-m |
| 0x54E200 ObjectSection::Construct | ObjectSection construct (section +0 = ObjectBase DTP id; +0xC8 object data) | C |

- Data: [CONTAINERS.md](../formats/CONTAINERS.md) (bigfile, CDRM, DRM v19), [FILESYSTEM.md](FILESYSTEM.md).
- Linux: `src/cdc/Cdc.{hpp,cpp}` (BigfileSet with patch first, CDRM, DRM relocations), `src/formats/`,
  `src/importer/`.
- Fidelity: **decoded** (ROADMAP "Bigfile index", "DRM v19 sections/relocs": tested). The extern/resource
  relocation semantics are marked unverified in the ROADMAP.
- Open: resource-relocation kinds; asynchronous read scheduling (`ArchiveFileSystem_RequestRead` 0x472890) and its
  priorities.

## 4. Scene, streaming and level loading

| Address | Name | Evidence |
|---|---|---|
| 0x5C1DA0 / 0x5C17D0 | STREAM_PollLoadQueue / STREAM_GetObjectTrackerByName | N-m / N-h |
| 0x5D13E0 STREAM_HookUnitPortalsBySignal / 0x5D10D0 STREAM_RelocateUnit_5D10D0 | portal relocation of a neighbour unit | C |
| 0x5CEC60 STREAM_PreStreamIn / 0x5CF070 STREAM_BindPortal | stream portals bound as `cdc::ScenePortal`s | C |
| 0x5DF8C0 / 0x5DF760 GAMELOOP_LevelChange | GAMELOOP_RequestLevelChangeByName / level change | N-m / C |
| 0x5DAB40 GAMELOOP_ProcessModeChange | quit / level change path from MAIN_PlayGame | C |
| 0x5C7CA0 Unit_BlendNeighbourLooks | unit look blended with neighbours (fog, ambient, PSSM) | C |
| 0x5B3A20 INSTANCE_SetUnitRecursive / 0x5D2AA0 Stream_HitPortal | instance moved to the unit it crosses into | C |
| 0x4A4D10 Cinematic_CreateUnitStream | cinematic stream names of a unit (Level +0x70 renderSettings → +0x1DC / +0x288) | C |

- Data: [LEVELS.md](../formats/LEVELS.md) (unit, terrain, portals at Terrain+0x04, 0x100 B, intros, lights, nav),
  `g_streamTracker` 0xDBAB40 (N-m).
- Linux: `src/game/Stream.cpp`, `src/game/World.cpp`, `src/formats/Level.cpp`, `src/scene/`.
- Fidelity: **decoded** for portals, relocation, neighbour loading and unit transitions (ROADMAP: tested). The load
  queue's timing and prioritisation are **reconstructed-approximation** (background loads in our own scheduler).
- Open: STREAM queue internals; the memory budget and eviction rules.

## 5. Entity / instance management

| Address | Name | Evidence |
|---|---|---|
| 0x5B3090 / 0x5B6DC0 | INSTANCE_ProcessAll / INSTANCE_PreProcessAll | N-m / N-l |
| 0x5BCC30 | INSTANCE_IntroduceInstance (intro rotation to instance +0x30; scale only with flags[1] & 0x10) | N-h (this audit) |
| 0x5BB160 / 0x5BB640 INSTANCE_IntroduceSavedInstanceWithIntro | INSTANCE_IntroduceSavedInstance(WithIntro) (log strings) | C (strings) |
| 0x5BA810 INSTANCE_InitFromObject / 0x5B5D20 INSTANCE_UpdateDistanceLodModel | model setup / distance LOD switch (needs oflags 0x400000) | C |
| 0x5B3750 / 0x5BC4E0 INSTANCE_ReallyRemoveInstance / 0x5BD0F0 INSTANCE_BirthObjectNoParent | INSTANCE_Post / ReallyRemoveInstance / BirthObjectNoParent | N-m |
| 0x5B3DD0 | INSTANCE_HideUnhideDrawGroup | N-m |
| 0x5BF770 / 0x5BF0E0 OBTABLE_SelectObjectFamily | OBTABLE_GetObjectID / object family (oflags2 0x400000 enemy, 0x80000000 physical) | N-h / C |
| 0x5BA480 INSTANCE_InitModelBirthEffects → 0x5BA000 ObjectEvents_RunMatching | birth effects of an instance | C |
| 0x5C2360 Unit_IntroduceInstancesAtLoad | dormant intros not introduced at load | C |

- Data: Instance +0x30 rotation, +0x100 intro, +0x160 markerList hit primitives, +0x294 animComponent_294 anim component, +0x2E0 ikSystem IK system;
  ObjectBase +0xC8 object data ([LEVELS.md](../formats/LEVELS.md), docs/GAMEPLAY.md). Globals
  `g_instanceList` 0xD98D54, `g_objectList` 0xDB94D0 (N-m / N-h).
- Messages: instances talk through `INSTANCE_Post(message, value)`. Message ids are catalogued in
  docs/GAMEPLAY.md and SCRIPTS.md (e.g. 0x11C hit, 0x196 checkpoint activate, 0x30 water damage) (C).
- Linux: `src/game/Objects.cpp`, `src/game/World.cpp`, `src/game/Game.hpp`, `src/formats/Scene.cpp`,
  `src/formats/Births.cpp`.
- Fidelity: **decoded** for introduction, families, births and messages used by gameplay;
  **reconstructed-approximation** for the per-frame process order (our `World::tick` order follows
  docs/GAMEPLAY.md, not a traced INSTANCE_ProcessAll).
- Open: the complete process order inside 0x5B3090 INSTANCE_ProcessAll; the full message table.

## 6. Player controller (Lara)

| Address | Name | Evidence |
|---|---|---|
| lara.drm state chart (player data +0x12508; conditions table 0x8B2838 kUpperBodyChartConditionTable, actions table 0x8B0A50 kLaraChartActionTable) | data-driven player state machine | C ([O lara.drm] docs/GAMEPLAY.md) |
| 0x760C40 PSCCF_ActionPressed_guess | indexes the 0x30-byte game-action table (chart inputs are actions, not buttons) | C |
| 0x73EDC0 Player_ReaimJumpToTarget | jump-to-target solver (velocity for a root delta under gravity) | C |
| 0x70F300 JumpQuery_TestArcMarkup / 0x70EC60 JumpQuery_CheckLedgeHit / 0x710100 JumpQuery_KeepFirstAccepted | jump sweep / ledge checks / first accepted box | C |
| 0x6FCB10 MarkupClass_CapsuleContainsPoint / 0x725B50 Ledge_CapsuleHitHolds | capsule test / hit holder | C |
| 0x728650 Ledge_ClassifyMarkup / 0x727BF0 Ledge_ClearanceTest | ledge markup classification / clearance test | C |
| 0x5D3860 Water_GetDepthClass / 0x5D77E0 Water_ClassifyInstanceDepth | water depth classes (0x100 wading, 0x40/0x20/0x10 swimming) / entry from the air | C |
| 0x755230 Player_UpdateBreathUnderwater | breath drain while the head is under water | C |
| 0x742770 BalanceController_Update | balance controller update | C |
| 0x75AA50 / 0x75AF90 | DeathState_Entry / DeathState_Process (90-frame wipe) | N-m |
| 0x5DCE20 Instance_GroundCheck / 0x5D3AF0 Collision_GetHitSurfaceFlags | ground check (floor rule, slide surfaces 0x0004 / 0x0040) | C |
| 0x7607C0 ChartCond_ButtonTimeCompare | input timing layer (controller input rules) | C (ROADMAP) |

- State machine: player states S### and transitions T### of the lara.drm chart, with `PlayerSC_*` condition
  classes (e.g. `PlayerSC_Grapple::OverhangDetected` 0x73AB70 PlayerSC_Grapple_OverhangDetected N-m, `PlayerSC_PushPull::MustDetach` 0x73F900 PlayerSC_PushPull_MustDetach C).
  The chart is decoded per feature in docs/GAMEPLAY.md; there is no complete dump.
- Data: lara.drm player data offsets (+0x6DC fallStartZ fall start z, +0x8E0 waterTop water top, +0x9C8.. grapple, +0xC7C.. prismatic
  push, …) in docs/GAMEPLAY.md; [ANIMGRAPH.md](../formats/ANIMGRAPH.md).
- Linux: `src/game/Player.cpp` (3 439 lines), `Traverse.cpp`, `Climb.cpp`, `Grapple.cpp`, `WallJump.cpp`,
  `src/game/Input.cpp`.
- Fidelity: **reconstructed-approximation**. Clip choice, thresholds and tuning are read from lara.drm and the exe
  (C); the controller is a native C++ state machine rather than an interpreter of the original chart (I, from
  the structure of Player.cpp). Self-tests compare against Wine traces (docs/SELFTEST.md).
- Open: a full chart interpreter or dump; 0x74BCF0 Ledge_WallHugShelfLookahead (MoveDir) and 0x6FC6B0 Markup_TestApproachSide (direction test) are marked not
  decoded in the citing code.

## 7. Physics and collision

| Address | Name | Evidence |
|---|---|---|
| 0x492B80 | PHYSICS_StepWorld (dt in 30 Hz frames, clamped to 2; 1.1538 = 30/26 sub-step) | N-m, C |
| 0x4F0AB0 / 0x4F1900 PHYSICS_StepWorldThunk | MultibodySystem_Step / step chain | N-l / C |
| 0x4EFB20 PhysBody_Integrate | body integration: v *= clamp(1 − dt × damping, 0, 1), damping at body +0x154 linearDamping (linear) / +0x158 angularDamping (angular) | **V** |
| 0x48E690 PhysBody_ApplyPhysicsRecord / 0x4DD820 PhysicsBodyTemplate_Init | physics-record damping → body / template defaults 0.01 | C |
| 0x48E710 Physics_CreatePrimShape / 0x48E330 PHYSICS_AddPrimitiveMass / 0x4E9100 MassProps_SetBoxInertia | shape only for primitives with flag 0x100 / mass / box inertia | C |
| 0x4DEE60 PhysPrimitive_ApplyBuoyancy | buoyancy force of a primitive in a water volume | C |
| 0x6AD070 WaterVolume_UpdateContents | water-volume update: gathers primitives via 0x4DEE60 PhysPrimitive_ApplyBuoyancy, re-arms damage | **V** (call) |
| 0x4923C0 Collision_ApplyHazardContactDamage / 0x48E040 HInfo_GetPrimitiveDamage / 0x4928C0 Collision_OverlapPairHandlerA / 0x492980 Collision_OverlapPairHandlerB | damaging contact handler / amounts / overlap pair handlers | C |
| 0x4935F0 Collision_CastSegment / 0x493330 COLLIDE_RayQuery / 0x48EF50 Collision_TerrainGroupFilter | collision segment queries with flag masks / rays / filters | C |
| 0x5EB9B0 CameraCollider_QueryTerrainFaces / 0x5EC360 CameraCollider_RayTerrain / 0x462E10 CollisionMesh_QueryFacesInBox | camera collider queries (face mask 2, skip group flag 0x200) | C |
| 0x4AACA0 | NtTerrainGroup::ResolveTerrainGroup | C |
| 0x5C2440 TerrainGroup_SetEnabled / 0x5C2480 TerrainGroup_IsEnabled | terrain group disable bits | C |
| 0x4F0B40 Ragdoll_CreateBoneBodyAndJoint / 0x4F1390 Ragdoll_ReadBone | ragdoll setup / 0x78-byte bone records | C |

- Data: [PHYSICS.md](../formats/PHYSICS.md), [COLLISION.md](../formats/COLLISION.md); HInfo primitives (sphere
  +0x16 buoyancy, box +0x38, capsule +0x2C; damage s16 at +0x1C / +0x3E / +0x32).
- Linux: `src/physics/Physics.{hpp,cpp}` on Jolt Physics, `src/collision/` (BVH over unit terrain and markup),
  `src/game/Hazards.cpp`, `JointSound.hpp`.
- Fidelity: **decoded** for collision geometry, query masks, materials and damping values;
  **reconstructed-approximation** for dynamics. The original solver is cdc engine code: [BINARIES.md](BINARIES.md)
  §5.3 finds no Havok, PhysX or other middleware strings [OBS]. The comment at `src/physics/Physics.cpp:1498`
  ("tru.exe's Vehicle is one Havok body") contradicts that and should say "rigid body". Linux uses Jolt with the original
  parameters converted.
- Open: the solver's contact model and joint stabilisation in 0x4F0AB0 MultibodySystem_Step (affects stacking and pressure plates);
  sub-step rules.

## 8. Animation and skeleton

| Address | Name | Evidence |
|---|---|---|
| 0x444BA0 AnimComponent_PlayAnimRequest → 0x4428A0 AnimLayer_PlayPattern | anim request → controller (blend spaces t_i = t_0 / len_0 × len_i, mirror flag 0x80) | C |
| 0x441FB0 AnimLayer_StartClip | clip start at (start − blend) frames; mirrored root motion (−x, −qy, −qz) | C |
| 0x44CAC0 AnimFragment_DecodeChannels / 0x44AEE0 AnimFragment_SetupComponentMasks / 0x432A70 AnimChannel_EvalPiecewiseLinear | channel data decode / bit-packed segments / piece-wise linear mode | C |
| 0x438C40 AnimComponent_SetLayerRate | playback rate (channel +0x50, 1/4096) | C |
| 0x443D00 IK_SolveChain / 0x445160 / 0x443C60 GenericLimbLockController_SetRecord / 0x443B50 GenericLimbLockController_SetTarget / 0x438F60 LimbLock_ProbeRay | IK chains / GenericLimbLockController ctor, parser / surface turn / probe ray | C |
| 0x6FD080 Lara_HeadLookAt / 0x6EFDA0 Player_SetupLimbLocks / 0x6EFD60 Player_FootLocksAllowed | head look-at / limb target callback / foot lock gate | C |
| 0x45FAB0 Cloth_SolveSubstep | hair cloth solver | C |
| 0x6A5660 AnimGraph_EnterState / 0x6B3DD0 AnimGraph_StartTransition_6B3DD0 / 0x6B4440 AnimGraph_HandleMessage / 0x6B4090 AnimGraph_PickUseTransition | object anim graph (Instance +0x294 animComponent_294): run / transition pick / stimulus / Lara's use pick | C |
| 0x5B1EA0 / 0x5B1F50 G2EmulationInstanceSetMode / 0x5B1FC0 G2EmulationInstanceQueryAnimation | G2EmulationInstanceSetAnimation / SetMode / QueryAnimation | N-m |

- Data: [ANIMATION.md](../formats/ANIMATION.md), [ANIMGRAPH.md](../formats/ANIMGRAPH.md). lara.drm has a
  116-segment skeleton + 37 hair bones and 1 744 clips decoded to their exact end offsets (ROADMAP).
- Linux: `src/anim/{Anim,Blend,Ik,Hair}.cpp`, `src/formats/AnimGraph.cpp`.
- Fidelity: **decoded** (clips, blending, mirroring, anim graph); IK and hair are
  **reconstructed-approximation** (the citing code lists deviations, e.g. Hair.cpp line 2).
- Open: the cdc AnimGraph (ObjectBase +0x64 hasAnimGraph) is unused by TR8 objects (C, 0x453100 AnimComponent_InitAnimGraph), so no work is needed there.

## 9. Camera

Full decode 2026-11-16: [CAMERA.md](CAMERA.md). It covers CameraManager 0xE804F0 g_CameraManager (59 slots, 15 camera types), the
state field +0x4C, mode requests via slot 17, TransitionCamera durations, and the platform carry (0x609830 CameraFocus_Update / 0x5FF650 LaraCamera_CarryWithPlatform /
0x7027B0 Player_GetCarrierVelocity).

| Address | Name | Evidence |
|---|---|---|
| 0x602690 LaraCameraRewrite::Update | LaraCameraRewrite (mode distances, focus, limits, collider; camera DTP 0x14) | C (ROADMAP, GAMEPLAY.md) |
| 0x5FFB00 LaraCamera_ApplyForcesAndDistance / 0x608B60 CameraForceController_Update / 0x5FFA90 LaraCamera_GetLookIdleWeight | force sets per controller / look-idle weight (0 until 5 s after the last look input) | C |
| 0x601D30 LaraCamera_ApplyModeAndTriggers / 0x5FEE10 LaraCamera_ResetModeSettings | default force sets | C |
| 0x5F0810 CameraCollider_PlainPullIn | pull-in (command 15) | C |
| 0x5FE800 CameraMarkup_GetCommandRecord → 0x6019D0 LaraCamera_ApplyCommandList / 0x606160 CameraRecord_UpdatePoint / 0x606310 CameraRecord_ApplyTowardPoint / 0x605ED0 CameraRecord_PointByMarkupIndex | level camera commands and records | C |
| 0x5E26F0 / 0x5E2D90 | AutoSplineCamera_Start / AutoSplineCamera_vf1_Update | N-m (this audit) |
| 0x60A000..0x60AF90 | CameraSpline (states 1 active, 2 paused, 3 done) | C |
| 0x5E1B60 | BaseCamera ctor (fov default π/2; gameplay takes 45° from the DTP) | C |
| 0x5F39F0 / 0x5EDF50 | CAMERA_SetMode / CameraManager_ToggleMode | N-m / N-l |
| 0x5E8750 CameraShake_StopById / 0x5E86F0 CameraShake_FindFreeSlot | camera shake stop / free slot | C |

- State machine:
  - Camera types 1-15 come from vtable slot 57 (vftable +0xE4: the camera of a type; 8 = AutoSplineCamera).
  - The committed camera mode is the field +0x54 (manual aim 23, on foot 1, ...). Mode requests go through slot 17.
  - Vftable +0x54 = slot 21 is the blended type switch; see [CAMERA.md](CAMERA.md).
  - CameraSpline has states 1/2/3.
- Linux: `src/game/World.cpp` (follow camera), `src/game/Camera.cpp` (splines), `src/render/Camera.hpp`.
- Fidelity: **decoded** for the follow camera's tuning and the reveal splines (ROADMAP: tested). The citing code
  marks some parts as not modelled [U] (the default yaw force set 11, the look-target blend 0x6009C0 LaraCamera_UpdateLookDirection), so the
  subsystem as a whole is **reconstructed-approximation**.

## 10. Cinematics

| Address | Name | Evidence |
|---|---|---|
| 0x456580 CinematicHandlerImpl::ParseHeader / 0x457100 CinematicHandlerImpl::DecodeFrames | CINE header / frame decode (lerp from floor(pos)) | C |
| 0x454BD0 CinematicHandlerImpl::PoseInstance (light loop 0x4551B0) | cinematic instance lights, bones without a track ride on their parent | C |
| 0x455910 CinematicHandlerImpl::UpdateCamera / 0x4545C0 Cine_ComputeDepthOfField / 0x4547D0 Cinematic_ApplyDofFilter | camera selection and vertical FOV / depth of field / DOF filter | C |
| 0x455D90 CinematicHandler_PlaceInstancesAtTails | end placement (header tails) | C |
| 0x453F80 CinePlayer_SlerpRotation / 0x454970 CinePlayer_BuildTransformLerp / 0x453630 CineReader_ReadBoneMatrix / 0x49C6F0 Quaternion_FromEuler | quaternion sign fix / transform / bone matrices / Euler Rz·Ry·Rx | C |
| 0x4561C0 Cinematic_IntroduceActors | cinematic introduces an instance | C |
| 0x4A12B0 | MOVIE_Play (Bink) | N-l |

- Data: [CINEMATICS.md](../formats/CINEMATICS.md), [VIDEO.md](../formats/VIDEO.md).
- Linux: `src/cine/Cine.{hpp,cpp}`, `src/app/game/Cinematic.cpp`, `src/video/` (Bink through libav).
- Fidelity: **decoded** (all 53 cinematics parse; playback tested per ROADMAP). Header +4 `alt` binding (0x4D12D0 UberObject_GetInstanceByIndex)
  is **unknown** [U].

## 11. Interaction (use / engage / push-pull / switches)

| Address | Name | Evidence |
|---|---|---|
| 0x719520 Lara_FindEngagementRecord / 0x6F3C60 Engagement_TestRecord | engagement: the use record's cylinder and facing cone | C |
| 0x6F3BB0 Player_FindCarriedObject → 0x6E7E90 Lara_UnstowPortable | engagement record's named object (g_belt / g_gauntlet*) | C |
| 0x6F3A50 Engagement_TestFacingCone | switch use cone (64° about 15° off +X) | C |
| 0x74AC00 PushPull_StateUpdate / 0x73F390 PushPull_ApplyProxyImpulse | prismatic push / pull (player data +0xC7C..+0xC88 pushImpulseMax) | C |
| 0x6B5890 Portable_MessageHandler / 0x6B53A0 Portable_Throw | portable objects (pick up, carry, throw; message 0x1AF) | C |
| 0x6C2530 AnimGraphObject_MessageHandler | receptacle (posts 0x165, calls script vt 49) | C |
| 0x4D86A0 switchD_006d5ed4::default / 0x4D4A00 UberSection_StartTransition / 0x4D7680 UberSection_ExecuteCommandTarget | uber-object state entry actions / transitions / action switch | C |
| 0x6D5EC0 | UberObjectSection_TR8_vf2 (entry action 0x1D engagement set) | N-m (this audit) |
| 0x4D7D50 / 0x4D3110 | UberObjectComposite_ctor / UberObjectSection_ModelMarkerAnchor_ctor | N-h (this audit, vftable store checked) |

- State machines: uber-object sections (states 0x1C, transitions 0x38, entry actions 0x10 records;
  [SCRIPTS.md](../formats/SCRIPTS.md), `src/formats/Uber.hpp`) and object anim graphs.
- Linux: `src/game/Objects.cpp`, `src/formats/Uber.{hpp,cpp}`, `src/script/`.
- Fidelity: **decoded** for engagement geometry and uber state machines; puzzles verified per chapter
  (docs/matrix). The 0x4D77A0 UberObjectComposite::SendCommand command dispatch is marked [I] in Objects.cpp.

## 12. Climbing and traversal

| Address | Name | Evidence |
|---|---|---|
| 0x707C60 FreeClimb_RootFromHold / 0x5D6F00 Markup_DisableBadPointCount | free-climb attach / 3-point markup rule (MUD 0x8000) | C |
| 0x6EC360 JumpQuery_CheckHorizontalReach / 0x6FC530 JumpQuery_CheckDirectionCone | hold reach / stick | C |
| 0x746F60 PlayerGrapple_UpdateFreeSwing / 0x745FA0 PlayerGrapple_UpdateWallRappel / 0x73C640 PlayerGrapple_JumpOff | grapple swing law / rappel and wall-run / jump-offs | C |
| 0x6C8840 GrappleRope_UpdatePerFrame → 0x6C5490 GrappleRope_WrapBends, 0x6B2CC0 GrappleRope_TestSegmentTrimmed, 0x6B3570 RopeBend_UpdateAndRepin | rope wrapping (bends, shortening, straightening) | C |
| 0x734B70 Ladder_GetRungCount / 0x72B920 Ladder_GetCurrentRung / 0x74DCD0 | ladder rung count / current rung / LadderRungAlignAnimTarget | C |
| 0x74B920 WallHug_ShelfClass / 0x737D60 Markup_GetSegmentFrame | wall-hug shelf test | C |
| 0x764AA0 PSCCF_AttachAngleAtLeast_guess → 0x733E00 WallHug_CornerAngle | corners | C |
| 0x7594C0 WallJump_Probe / 0x758F70 WallJump_AcceptWallFace / 0x5D3BA0 WallJump_FaceIsWall | wall-jump attach (flag 0x80 → 0; returns 1/2) / wall verticality / flagged faces | **V** (0x7594C0) |
| 0x742770 BalanceController_Update | balance beam controller | C |

- Data: markup types (8 rails, 9 ladders, 13 perches, 14 beams, 15 pillars, 16-20 free-climb holds) in
  [COLLISION.md](../formats/COLLISION.md) / docs/GAMEPLAY.md.
- Linux: `src/game/{Traverse,Climb,Grapple,WallJump}.cpp`, Player.cpp.
- Fidelity: **decoded** constants and rules, implemented with a native state machine
  (**reconstructed-approximation** where the citing code says "not traced").

## 13. Combat and targeting

| Address | Name | Evidence |
|---|---|---|
| 0x6F5030 PLAYER_TakeDamage / 0x6F5160 Health_Tick / 0x702FC0 Health_ApplyFallDamage | Lara's health / hit priority and invulnerability | C |
| 0x6F1790 FallDamage_Curve | fall-damage curve (piecewise linear, 0.5 × max knee) | **V** |
| 0x6C9E50 Weapon_Fire / 0x6C64D0 Weapon_HitscanHit | fire function / hitscan | C |
| 0x6C9670 Projectile_OnHit | projectiles (class 4) | C |
| 0x713200 Targeting_CheckLineOfSight → 0x713090 Targeting_CastSightRay → 0x4935F0 Collision_CastSegment | targeting line-of-sight ray (flags 0xC5AC1983) | C |
| 0x70DB20 AccurateAim_Start / 0x7035F0 Combat_GetArmSecondTarget | accurate aim / dual target hand-off | C ([I] steering) |
| 0x715020 Combat_OpenHeadShotAim / 0x718EA0 Combat_CloseHeadShotAim / 0x718FD0 HeadShot_End / 0x7189C0 Combat_StartAdrenalineMode | adrenaline head shot: time scale ramp, aim open/close | C |
| 0x69F1E0 Combat_AreaHit | area damage (grenades, squibs) | C |
| 0x716F30 Player_HandleAnimEvent → 0x6FFED0 Melee_PostLimbContact | melee limb contacts (events 0xE/0xD) | C |
| 0x6E68B0 Mjolnir_GroundPoundHits / 0x6E8370 Hud_UpdateWeaponClip | Mjolnir ground pound / HUD clip | C |

- Linux: `src/game/{Combat,Aim,Melee,Gadgets,Breakables}.cpp`.
- Fidelity: **decoded** values (damage tables, invulnerability, curves); targeting steering is
  **reconstructed-approximation**.

## 14. Weapons and inventory

| Address | Name | Evidence |
|---|---|---|
| 0x704930 Lara_CycleWeapon | Change Weapon cycle (pistols → secondary → hammer) | C |
| 0x6EE930 Tailoring_GetAmmoStartAmount / 0x6EEAE0 Tailoring_GetAmmoMaxAmount | tailoring ammo start / max tables | C |
| 0x6F5E70 Player_PickupAmmoOrHealthPack / 0x6F4EF0 Player_Heal | ammo / health pickups | C |
| 0x6E75A0..0x6E76A0 | tailoring setters (game state +0x3EF98..+0x3EFAC) | C (ROADMAP) |
| 0x5D5F80 Rewards_BuildTotals / 0x5DB6A0 Rewards_Collect / 0x5D6170 Rewards_GetRelicHealthFactor | reward table / collecting reward n / relics doubling health | C |

- Data: generalbank DTP 36 reward table (179 treasures, 6 relics). `docs/formats/INVENTORY.md` documents the
  `ou-import` install inventory, not in-game inventory.
- Linux: `src/game/Combat.cpp` (weapons, Tailoring), `src/game/Progress.*`, `src/ui/Hud.cpp`.
- Fidelity: **decoded** for loadouts and pickups; the in-game inventory structure (game state layout beyond the
  fields cited) is **unknown** as a whole.

## 15. AI (enemies)

| Address | Name | Evidence |
|---|---|---|
| RTTI `EnemyBehavior_*` (Patrol, PatrolMove, PatrolAttack, PatrolLookTurn, Investigate*, Search*, Flank, Sidestep, Combat, RangedCombat, Reload, Idle, Nap…) | behaviour classes, one vftable each | RTTI ([FUNCTION_DATABASE.md](FUNCTION_DATABASE.md)) |
| 0x635920 EnemyBehavior_PatrolAttack_vf4 / 0x6365B0 EnemyBehavior_Flank_vf3 / 0x677D70 EnemyBehavior_Sidestep_vf3 / 0x61DA60 EnemyBehavior_Investigate_vf4 / 0x61DD10 EnemyBehavior_Investigate_vf13_OnMessage | PatrolAttack_vf4 / Flank_vf3 / Sidestep_vf3 / Investigate_vf4 / Investigate_vf13_OnMessage | N-h / N-m (this audit) |
| 0x666D10 EnemyState_Fire_vf7 / 0x666EB0 EnemyState_Fire_vf9 / 0x66C500 / 0x67ED20 | EnemyState_Fire vf7 / vf9, EnemyState_Death_vf7, EnemyState_RegenerateDeath_vf7 | N-h / N-m (this audit) |
| 0x63C190 Enemy_Init / 0x63C7A0 Enemy_IntroBirth → 0x63AC40 EnemyAI_SelectPatrolPath → 0x62F520 EnemyPatrolPath_BuildFromPath | enemy data (magic 0xDAF00018) / intro data | C |
| 0x620380 Enemy_RegenerateDecideOnLethalHit / 0x613B40 Enemy_GetDeathCategory / 0x642210 EnemyDeath_PickClip | hit decision / death category / attack by quadrant | C |
| 0x622670 EnemyFlank_NodeCost / 0x62D930 EnemyFlank_UpdateSide / 0x637D10 EnemyFlank_FindPosition → 0x632F80 EnemyFlank_SearchPlannerNodes | flank cost / side re-evaluation / position search | C |
| 0x61F990 EnemyAI_ClampGoalToGuardZone / 0x61F5D0 EnemyAI_IsNodeClaimed / 0x622C80 EnemyAI_IsInGuardZone | zone clamp 0.8 / guard zone | C |
| 0x48BAB0 NavLinks_CreateForUnit → 0x48B770 NavLink_Create / 0x41C7D0 / 0x41C8C0 | NavPower links / bfx_AddNavGraph / bfx_NavGraph_AddResource | C / N-h |
| 0x60E690 MoveNav_Init | MoveNav | C |

- State machines: behaviour priorities in docs/GAMEPLAY.md (e.g. PatrolAttack priority 20); EnemyState_* states.
- Linux: `src/game/ai/{Enemy,EnemyData,Nav}.cpp`.
- Fidelity: **reconstructed-approximation**. Ours "stays a native state machine following these priorities"
  (docs/GAMEPLAY.md line 3794). Navigation is our A* over the NavPower areas, not the bfx middleware (Nav.cpp
  line 2). Behaviour classes have 4–6 of 15–18 slots cited (db/rtti.tsv).
- Open: the bfx/NavPower path planner (509 bfx library functions); behaviour slot semantics.

## 16. Environment (water, weather, wind, foliage)

| Address | Name | Evidence |
|---|---|---|
| 0x69DA80 Water_GetWaveHeight / 0x69DFB0 Water_SetWaveShaderParams | sea waves Σ hᵢ(sin(…) − 1) via CRT sin 0x813680 CRT_CIsin / wave VS constants c60-c63 | **V** (0x69DA80) / C |
| 0x6D9DA0 Underwater_UpdateState / 0x5EA200 Water_GetCameraDepthUnderSurface / 0x5C78A0 Unit_ApplyOwnScreenFilter / 0x5C1F50 Unit_GetFogSet | under-water state / camera under water / screen filters / fog | C |
| 0x6D8C20 Water_DrawUnderwaterPass / 0x6D6640 UnderwaterRays_BuildMesh / 0x6D7CB0 UnderwaterRays_UpdateCornerClocks | under-water light rays | C |
| 0x6AC340 WaterVolume_HandleMessage / 0x6C10D0 WaterVolume_Process | damaging water (eitr) | C |
| 0x546FC0 Weather_Process / 0x545950 Weather_UpdateRain / 0x53A650 Weather_LightningFarLight / 0x53A860 Weather_SpawnRainSplashes / 0x5346A0 Weather_DrawRainDrops | weather object per frame / lightning timer / far light / rain hits / drop quads | C |
| 0x53C3F0 Wind_Retarget / 0x52E460 Wind_Evaluate / 0x53C9F0 Wind_GetAtPoint | wind retarget / evaluation / wind at a point | C |
| 0x499B40 Bendie_UpdateInstance / 0x490900 Bend_ApplyWind / 0x48FD70 Bendie_Setup | bend (foliage) objects | C |

- Data: [EFFECTS.md](../formats/EFFECTS.md) "Weather"; docs/RENDERING.md "Under water".
- Linux: `src/fx/Weather.cpp`, `src/game/{Water,Weather,Bend}.cpp`, `src/render/{Water,WaterField,Ocean,Fluid}.cpp`.
- Fidelity: **decoded** for the original water/weather ("Original" preset). The Enhanced water (FFT swell, eWave
  field, PBF splashes) is our own design, not a reconstruction.

## 17. Particles and effects

| Address | Name | Evidence |
|---|---|---|
| 0x543F70 FX_StartParticleEmitter / 0x540B80 Fx_UpdateEmitters / 0x54C300 Particle_Update / 0x54AEC0 FX_DrawParticleSprites | particle start / emitter update / particle update / sprite draw | C |
| 0x547B40 FX_RunEffectCommand | effect command switch (GenericFXObject) | C |
| 0x539500 Ribbon_Update / 0x52DBC0 Ribbon_AddFaceQuad | ribbons | C |
| 0x535FA0 FX_DrawGlow_Setup_guess / 0x536280 FX_DrawGlow | glows | C |
| 0x512D60 ViewFog_AddFogBlock / 0x519F20 PCRender_MipBlur / 0x51A530 cdc::PCFeedbackEffect::EffectDrawable::EffectDrawable / 0x51B1D0 cdc::PCNoiseEffect::EffectDrawable::EffectDrawable | screen filters: fog block / blur / feedback / noise grid | C |
| 0x6D3160 Breakable_MessageHandler_6D3160 / 0x6D2D70 Breakable_Update / 0x6D4030 Breakable_SpawnPieces | class-30 breakables | C |

- Data: [EFFECTS.md](../formats/EFFECTS.md).
- Linux: `src/fx/Fx.{hpp,cpp}`, `src/render/shaders/filter.glsl`, `src/game/Breakables.cpp`.
- Fidelity: **decoded** (fx is the third largest cited area: 87 functions, 72 KB).

## 18. Rendering pipeline

Per-frame pass order traced 2026-11-16: [RENDER_PIPELINE.md](RENDER_PIPELINE.md).

| Address | Name | Evidence |
|---|---|---|
| 0x5239C0 / 0x522580 PCDeviceManager_CreateDevice / 0x522060 PCDeviceManager_BuildPresentParams / 0x522900 PCDeviceManager_HandleDeviceLost | PCDeviceManager_Create / CreateDevice / BuildPresentParams / HandleDeviceLost | N-h |
| 0x5071B0 / 0x507270 PCRenderDevice_CreateRenderModel / 0x507330 PCRenderDevice_CreateRenderTerrain | PCRenderDevice_CreateTexture / CreateRenderModel / CreateRenderTerrain | N-h |
| 0x50EA80 PCRenderModel_ctor / 0x50EB30 PCRenderModel_Finalize / 0x511240 PCRenderTerrain_ctor | PCRenderModel ctor / Finalize / PCRenderTerrain ctor | N-h |
| 0x5150E0 | PCScene_Draw | N-m |
| 0x502B70 / 0x527A80 PCStateManager_SetBlendMode | PCStateManager_SetRenderState / SetBlendMode (material +0x38 blendMode) | N-h |
| 0x505A90 PCMaterial_SetTexturesAndPsConstants / 0x506040 PCMaterial_BeginOpaquePass / 0x5066A0 PCDrawable_DrawTranslucent / 0x506880 PCMaterial_DrawColorPass | PCMaterial textures / cull / translucent pass / fog constants | C |
| 0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists / 0x511810 PCRenderTerrain_DrawColourPass / 0x511E20 PCRenderTerrain_DrawShadowPass | model batch LOD, depth write / terrain groups / no-shadow groups | C |
| 0x5042B0 PCRender_AssignLightSlots / 0x50A5F0 PCRenderLight_UploadSlot / 0x50B910 / 0x504A60 PCLightManager_BuildAttenuationAtlas / 0x504CC0 PCRenderLight_BuildSpecialLightSet | light slots / light table upload / PCRenderLight_BuildRegisters / attenuation atlas / special lights | C / N-m |
| 0x50CCB0 PCRenderLight_RenderPssmShadows | PSSM sun shadows | C |
| 0x508570 cdc::PCRenderDevice::SetIrradianceState / 0x55FB60 RenderEntity_SetupLights → 0x55F530 SceneEntity_SampleIrradiance | irradiance SH state / probe selection | C |
| 0x515530 cdc::PCShaderLib::Fill / 0x5263A0 PCVertexShaderTable::PCVertexShaderTable / 0x526440 PCPixelShaderTable::PCPixelShaderTable | PCShaderLib fill / VS / PS tables | C |
| 0x514680 PCScene_UploadFogConstants / 0x514D90 ViewFog_FillRemainingWeight | distance fog for the frame | C |
| 0x509630 cdc::PCRenderDevice::EndFrame → 0x51A2E0 PCFeedbackEffect_CopyFrame | feedback (previous frame) | C |
| 0x5CE800 Reflection_RenderMirroredScene / 0x5C5740 Reflection_MirrorCameraMatrix | mirror render | C |
| 0x5289D0 / 0x528DB0 | VertexFormatToD3DDeclType / PCStreamDecl_CreateD3DResource | N-h |

- Data: [MATERIALS.md](../formats/MATERIALS.md), [MESHES.md](../formats/MESHES.md),
  [SHADERS.md](../formats/SHADERS.md), [TEXTURES.md](../formats/TEXTURES.md), docs/RENDERING.md.
- Linux: `src/render/vk/VkRenderer.cpp` (Vulkan 1.3), `src/render/gl/GlRenderer.cpp`,
  `src/render/OriginalShading.cpp` and `ShaderTranslate.cpp` (D3D9 SM3 → GLSL of the original shaders),
  `src/scene/Assets.hpp`, `src/formats/{Model,Shader}.cpp`.
- Fidelity: **decoded** for materials, shaders (translated originals), lights, PSSM and filters. The Enhanced
  features (RT shadows/reflections, CORTAO AO, FSR) are additions.
- Open: the draw-list order inside PCScene_Draw (render passes are reconstructed from docs, not traced end to end).

## 19. Lighting and ambient occlusion

- Original: per-object light sets (0x5042B0 PCRender_AssignLightSlots), up to 3 special lights (0x504CC0 PCRenderLight_BuildSpecialLightSet), irradiance SH c70-c76 (0x508570 cdc::PCRenderDevice::SetIrradianceState),
  light maps from terrain/model instance textures (C). The original has no AO pass (I: none cited, and no AO
  shader in the ShaderLibs survey is mentioned in SHADERS.md).
- Linux: `src/render/OriginalShading.cpp`, `src/render/sun.glsl`, `src/render/Cortao.cpp` (CORTAO screen-space AO,
  default since 0.51.0, scaling only the translated ambient registers).
- Fidelity: original lighting **decoded**; AO is an addition (not a reconstruction).

## 20. Audio

| Address | Name | Evidence |
|---|---|---|
| FMOD Ex (statically linked: 1 232 functions, 51 `FMOD::` classes) | middleware | Library ([FUNCTION_DATABASE.md](FUNCTION_DATABASE.md)) |
| 0x5920B0.. | SoundPlex create switch | C (ROADMAP) |
| 0x590970 cdc::SoundPlexAssignment::SoundPlexAssignment / 0x583490 SoundPlex_SelectorPick / 0x583960 SoundPlexMaterialList_FindEntry / 0x587920 SoundPlex_CreateChoiceList / 0x590CE0 cdc::SoundPlexEnvelope::SoundPlexEnvelope | SoundPlex nodes: assignment / selector / material list / choice list / envelope | C |
| 0x5850E0 Sound_Compute3DAttenuation → 0x585070 Sound_RolloffCurve / 0x57FD50 SoundListener_Update | 3D rolloff / listener between camera and Lara | C |
| 0x587620 SOUND_CreateDspForEffectType → 0x582EC0 SOUND_SetDspEffectParams / 0x582270 SOUND_SetSfxReverbParams / 0x58DD80 SoundCategories_Update | DSP type mapping / parameters / SFX reverb / category DSP | C |
| 0x5950A0 MusSequencer_Tick / 0x594520 MusicSeq_ProcessTracks / 0x580F80 MusSeq_DispatchMeta / 0x595250 Music_UpdateStreamClock | music sequencer tick / track loop / meta dispatch / stream clock | C |
| 0x593EB0 MusicSlot_RequestTrack / 0x594D10 MusicSlot_Update / 0x593D10 SOUND_StopAllWorldSounds | music player slots / per-slot update / stop all | C |
| 0x5957A0 MUL_DecodeAdpcmBlock / 0x595670 Audio_InitMulDecoderTables | `.mul` ADPCM decoder / op table | C |
| 0x4F2B00 JointSoundManager::Register / 0x4F3540 JointSoundManager::Update | joint-sound manager | C |

- Data: [AUDIO.md](../formats/AUDIO.md).
- Linux: `src/audio/{Audio,Mixer,Dsp,Mus,MusicPlayer,SoundPlex}.cpp`, `src/app/game/Sound.cpp` (SDL3 audio,
  own mixer and FMOD DSP stand-ins).
- Fidelity: **decoded** for formats, music and SoundPlex graphs; FMOD's mixer and DSPs are
  **reconstructed-approximation** (ROADMAP "Sound events": Partial).

## 21. UI, HUD and fonts

cdc UI widgets, screens and the front-end state machine: [UI.md](UI.md). The font layout is in [../formats/UI.md](../formats/UI.md).

| Address | Name | Evidence |
|---|---|---|
| 0x474C90.. 0x476BC0 Font_PrintFormatted / 0x5C5A30 | Font_* (cursor, scale, height, text width, printf) / Font_Flush (the name is the menu hook's; the function is the frame end: EndScene of the main scene, the 2-D scene, EndFrame vt 0x10, docs/re/RENDER_PIPELINE.md §2 / §10) | N-m |
| 0x476D80 Text_DrawKeyHighlight / 0x476540 Font_DrawText / 0x475350 Font_FindGlyph | text draw (`\x1B` highlight) / glyph draw / glyph lookup | C |
| 0x5A7C20 UIText_ExpandButtonPrompts | button prompts (U+1800 + i) | C |
| 0x789770 SaveSlot_BuildAutosaveName | load/save slot naming | C |
| 0x52E8B0 / 0x52E880 GAMELOOP_IsWipeDone | GAMELOOP_SetScreenWipe / IsWipeDone | N-m |
| 0x583D50 Subtitle_Reset / 0x583DB0 Subtitle_Push / 0x583E20 Subtitle_DrawAndTick | subtitle two-line ticker | C |

- RTTI: `cdc::UIWidgetBase`, `cdc::UISlider`, `cdc::UIPDAMapWidget`, PDAMap classes — mostly uncited
  (priority list entries 37 and 82).
- Linux: `src/ui/{Ui,Hud,Art}.cpp`, `src/locale/`.
- Fidelity: **reconstructed-approximation** (menus rebuilt to match captures; the cdc UI widget system itself is
  not reimplemented).

## 22. Save, load and checkpoints

Original save buffer and `.TRUSave` file layout: [SAVEGAME.md](SAVEGAME.md). The PC writer produces `<name>.TRUSave`;
the `savegame%02d.sav` table is a generic storage registration.

| Address | Name | Evidence |
|---|---|---|
| 0x5570F0 SAVE_SaveGame | Save Game: buffers every live instance (0x5568C0 SAVE_BufferAll), then 0x555BE0 SAVE_WriteGameState | **V** (calls) |
| 0x557130 SAVE_RestoreGame / 0x556E90 SAVE_RestoreCheckpoint | Restore Game / checkpoint restore (clock, inventory, outfit, reverb) | C |
| 0x556310 SAVE_AllocBlock | save buffer checks ("illegal save type", limit 0x140000) | C |
| 0x5D40C0 LEVEL_SpawnPlayerAtCheckpoint / 0x6B0040 Checkpoint_Birth | respawn intro (`checkpoint` / `invis_checkpoint`) / checkpoint birth | C |
| 0x6F55A0 Player_RequestCheckpointRestore | death wipe → reload checkpoint (flag 0x80000) | C |
| 0x5DE2B0 LEVEL_SelectPlayerOutfit | outfit on load (l1_seatop forces the warm wetsuit) | C |
| 0x78B550 Save_GetDirectory / 0x7744E0 Storage_RegisterCategories | save file paths / slot handling | C ([SAVES.md](../SAVES.md)) |

- Data: [SAVES.md](../SAVES.md).
- Linux: `src/save/Save.cpp` (versioned JSON + CRC, atomic slots), `src/game/Stream.cpp` (checkpoints).
- Fidelity: **reconstructed-approximation** by design. The original's semantics (what is saved and when) are
  followed, but the format is our own; original save files are not read.

## 23. Scripting and events

| Address | Name | Evidence |
|---|---|---|
| 0x57CE50 ScriptExec_Interpret | SCMD interpreter: opcode = word >> 24, `op − 1` jump table of 133 cases at 0x57E52C kScriptOpcodeJumpTable, per-opcode counters at 0xCC4B58 g_ScriptOpcodeCounters | **V** |
| 0x57B560 ScriptObject_Run / 0x57AF00 ScriptVM_CallConstructorFunction / 0x57C830 ScriptObject_ChangeState / 0x574960 ScriptVM_StartLatentNative | StartObject state 0 / constructor call / STATE (ends other threads) / latent native | C |
| 0x57B380 | cdc_ScriptObject_CallFunction | N-l |
| `Ns*_ScriptType` RTTI classes (e.g. `NsLaraBase_ScriptType`, `NsUIScreen_ScriptType`) | native bindings of the script types; their (type, function index) → handler mapping is not decoded | RTTI / I |
| 0x4A3200..0x4A32C0, 0x795DB0 | ScriptLog* / ScriptPrint* / NsCoreBase_PrintString | N-m / N-h / N-l |
| 0x5CD520 TriggerVolume_TestInstancesInside / 0x5CD1B0 TriggerVolume_TestPlayer / 0x5CCC20 ScriptTrigger_TestPlane | trigger volume / plane tests | C |
| 0x4937A0 PhysMultibody_CheckRangeWatches / 0x49A5C0 PhysJoint_AddRangeWatch | multibody range watches | C |
| 0x5BA280 INSTANCE_SetupSplineMover / 0x5CF260 SplineMover_Update | spline mover setup / update | C |

- Data: [SCRIPTS.md](../formats/SCRIPTS.md) (sections type 8, `Ns*_ScriptType` classes in RTTI).
- Linux: `src/script/{Vm,Script}.cpp`.
- Fidelity: **reconstructed-approximation**. A bounded VM executes the common opcodes; unsupported paths fall
  back to static links (ROADMAP "Scripts": Implemented, not Tested). 227 script functions are cited.
- Open: opcode 0x65 (docs/audit/BUGS.md line 570), collections, persistent sleeping fibers, most native bindings
  (`NsUIScreen_ScriptType` and `NsLaraBase_ScriptType` slots are in the priority list).

## 24. Input

| Address | Name | Evidence |
|---|---|---|
| 0x480E50 | InputSystem_GetAxisValue | N-m |
| 0x487710 Input_SetDefaultBindings | default virtual-pad → key table | C |
| 0x4868F0 (in Input_InitActionMaps) / 0x480BC0 InputMapper_Init | action map (generalbank DTP 47) handed to the mapper / action → control binding | C |
| 0x760C40 PSCCF_ActionPressed_guess | game-action table (0x30 bytes per action) | C |
| 0x4817B0 Rumble_Tick / 0x481160 RumbleSlot_Advance / 0x4811E0 RumbleSlot_Evaluate / 0x484940 PCXInputDevice::SetMotors | rumble manager tick / advance / evaluate / XInput motors | C |

- Linux: `src/platform/Input.cpp` (SDL3 keyboard/mouse/gamepad, hotplug), `src/game/Input.cpp`,
  `src/game/Feedback.cpp` (rumble), config `controls`.
- Fidelity: **decoded** (defaults, action map, rumble); the device layer is SDL3 in place of the original's
  `PCXInputDevice` / `PCMouseDevice` / `PCKeyboardDevice` classes (RTTI). The imports have no XINPUT/DINPUT DLL and
  BINARIES.md finds no DirectInput strings, so [I] XInput is loaded at runtime (`LoadLibraryW` is called from 0x4824F0 XInput_LoadLibrary,
  in the input address range; not verified).

## 25. Configuration

| Address | Name | Evidence |
|---|---|---|
| 0x4791D0 / 0x4796B0 Registry_SaveSettings | Registry_LoadSettings / SaveSettings | N-h |
| 0x477EA0 / 0x478010 Registry_SaveOptions | Registry_LoadOptions / SaveOptions | N-m |
| 0x51E120 / 0x51DA80 PCDisplaySettings_SaveToRegistry | PCDisplaySettings_LoadFromRegistry / SaveToRegistry | N-h |
| 0x5D3CF0 | GAMELOOP_InitTimeFields | N-m |

- Linux: `src/config/Config.{hpp,cpp}` (JSON config shared with the launcher), `config::GameConfig`.
- Fidelity: **reconstructed-approximation** (same options, own storage).

## 26. Localisation

| Address | Name | Evidence |
|---|---|---|
| 0x49A800 Locale_LoadLocalsBin / 0x49A7A0 Locale_GetString | locals.bin loader / getter (out-of-range, empty, invalid UTF-8 rules) | C |
| 0x597DC0 Utf8_Validate | UTF-8 check | C |
| 0x4A0720 MovieSubtitles_Load / 0x4A0910 MovieSubtitle_Update | lang_* table, subtitle cue parser | C |
| 0x4538D0 CineStream_ParseSubtitles | per-frame subtitle blob | C |
| 0x4A0C70 MOVIE_Open | Bink audio track = language index | C |

- Data: [TEXT.md](../formats/TEXT.md).
- Linux: `src/locale/Locale.{hpp,cpp}`.
- Fidelity: **decoded** (ROADMAP: tested, all 6 variants).

---

## Windows → Linux mapping

| Original system | RE evidence | Existing Linux implementation | Required work |
|---|---|---|---|
| Player controller | lara.drm state chart (S/T ids, conditions 0x8B2838 kUpperBodyChartConditionTable, actions 0x8B0A50 kLaraChartActionTable) decoded per feature; key solvers 0x73EDC0 Player_ReaimJumpToTarget, 0x70F300 JumpQuery_TestArcMarkup, 0x728650 Ledge_ClassifyMarkup; wall jump 0x7594C0 WallJump_Probe **V**; fall damage 0x6F1790 FallDamage_Curve **V** | `src/game/Player.cpp`, Traverse/Climb/Grapple/WallJump, a native state machine with tuning from lara.drm | A complete chart dump to check state coverage; decode the cited open functions (0x74BCF0 Ledge_WallHugShelfLookahead, 0x6FC6B0 Markup_TestApproachSide); keep Wine-trace self-tests as the reference |
| Physics (Jolt vs original) | cdc multibody solver (no middleware, BINARIES.md §5.3): PHYSICS_StepWorld 0x492B80, 0x4F0AB0 MultibodySystem_Step, integration 0x4EFB20 PhysBody_Integrate **V**, buoyancy 0x4DEE60 PhysPrimitive_ApplyBuoyancy, shapes 0x48E710 Physics_CreatePrimShape | `src/physics/Physics.cpp` on Jolt with converted original parameters (mass, inertia, damping 0.3/s, buoyancy) | Decode the contact/joint solver to bound Jolt's deviations (stacking, plates, bikes); document per-feature deltas; keep gameplay independent of the renderer; fix the "Havok" wording in Physics.cpp |
| Animation | anim request 0x444BA0 AnimComponent_PlayAnimRequest → 0x4428A0 AnimLayer_PlayPattern, 0x441FB0 AnimLayer_StartClip, channel decode 0x44CAC0 AnimFragment_DecodeChannels; anim graph 0x6A5660 AnimGraph_EnterState / 0x6B3DD0 AnimGraph_StartTransition_6B3DD0; IK 0x443D00 IK_SolveChain / 0x445160 cdc::GenericLimbLockController::GenericLimbLockController; hair 0x45FAB0 Cloth_SolveSubstep | `src/anim/*`, `src/formats/AnimGraph.cpp` | Close the IK/hair deviations listed in the code; nothing major open for clips |
| Camera | LaraCameraRewrite 0x602690 LaraCameraRewrite::Update, force sets 0x5FFB00 LaraCamera_ApplyForcesAndDistance, level camera records 0x5FE800 CameraMarkup_GetCommandRecord, AutoSplineCamera 0x5E26F0 AutoSplineCamera_Start/0x5E2D90 AutoSplineCamera_vf1_Update | `src/game/World.cpp` follow camera, `src/game/Camera.cpp` splines | The default yaw force set 11 and look-target blend 0x6009C0 LaraCamera_UpdateLookDirection (marked [U]) |
| Rendering | PCDeviceManager/PCRenderDevice (N-h), materials 0x527A80 PCStateManager_SetBlendMode / 0x5066A0 PCDrawable_DrawTranslucent, lights 0x5042B0 PCRender_AssignLightSlots / 0x50B910 PCRenderLight_BuildRegisters, PSSM 0x50CCB0 PCRenderLight_RenderPssmShadows, filters 0x519F20.., shader libs 0x515530 cdc::PCShaderLib::Fill | Vulkan 1.3 + GL renderers with D3D9 SM3 → GLSL translation of the original shaders | Trace PCScene_Draw 0x5150E0 pass order end to end; RT/FSR stay optional additions |
| Water | waves 0x69DA80 Water_GetWaveHeight **V** / 0x69DFB0 Water_SetWaveShaderParams, under-water 0x6D9DA0 Underwater_UpdateState / 0x6D8C20 Water_DrawUnderwaterPass / 0x5C78A0 Unit_ApplyOwnScreenFilter, volumes 0x6AD070 WaterVolume_UpdateContents **V**, buoyancy 0x4DEE60 PhysPrimitive_ApplyBuoyancy, entry S104/S105 (CHANGELOG 0.50.0) | Original preset: decoded waves/filters/rays; Enhanced: `src/render/{Water,WaterField,Ocean,Fluid}.cpp` (own design) | Keep Original as the fidelity reference; Enhanced remains a non-original option (its swell is part of gameplay only with Enhanced+FFT) |
| AO / lighting | light slots 0x5042B0 PCRender_AssignLightSlots, SH irradiance 0x508570 cdc::PCRenderDevice::SetIrradianceState, light maps; no original AO (I) | `OriginalShading.cpp`, `sun.glsl`, CORTAO AO (`src/render/Cortao.cpp`) scaling the ambient registers only | No RE work; keep AO off in fidelity comparisons (viewer parity tests run `--ao off`) |
| Input (SDL3) | defaults 0x487710 Input_SetDefaultBindings, action map 0x4868F0 (in Input_InitActionMaps) (generalbank DTP 47), action table 0x760C40 PSCCF_ActionPressed_guess, rumble 0x4817B0 Rumble_Tick, axis 0x480E50 InputSystem_GetAxisValue, `PCXInputDevice` / `PCMouseDevice` / `PCKeyboardDevice` RTTI | `src/platform/Input.cpp` (SDL3), `src/game/Input.cpp`, `src/game/Feedback.cpp` | Check the runtime XInput load (0x4824F0 XInput_LoadLibrary, inferred); dead-zone and axis curve of 0x480E50 if any deltas are reported |
| Interaction | engagement 0x719520 Lara_FindEngagementRecord / 0x6F3C60 Engagement_TestRecord, records 0x6F3BB0 Player_FindCarriedObject, uber state machines 0x4D86A0 switchD_006d5ed4::default / 0x4D4A00 UberSection_StartTransition, portables 0x6B5890 Portable_MessageHandler | `src/game/Objects.cpp`, `src/formats/Uber.*`, `src/script/` | Command dispatch 0x4D77A0 UberObjectComposite::SendCommand (marked [I]); remaining uber action types |
| UI | Font_* (N-m), text draw 0x476D80 Text_DrawKeyHighlight, prompts 0x5A7C20 UIText_ExpandButtonPrompts, cdc UI widgets (RTTI, mostly uncited) | `src/ui/{Ui,Hud,Art}.cpp` rebuilt from captures | Decode the cdc UI widget / PDAMap classes if menu fidelity issues come up; low priority |
| Audio | FMOD Ex statically linked (library); SoundPlex 0x5920B0.., music 0x5950A0 MusSequencer_Tick / 0x593EB0 MusicSlot_RequestTrack, `.mul` 0x5957A0 MUL_DecodeAdpcmBlock, DSP mapping 0x587620 SOUND_CreateDspForEffectType | `src/audio/*` on SDL3 with own mixer and DSP stand-ins | Remaining SoundPlex node semantics (ROADMAP: Partial); FMOD DSP parity for reverb/EQ |
| Save / load | Save Game 0x5570F0 SAVE_SaveGame **V** (calls), Restore 0x557130 SAVE_RestoreGame / 0x556E90 SAVE_RestoreCheckpoint, checkpoints 0x5D40C0 LEVEL_SpawnPlayerAtCheckpoint, death reload 0x6F55A0 Player_RequestCheckpointRestore | `src/save/Save.cpp` (own JSON format), `src/game/Stream.cpp` | None required for parity; importing original saves would need the 0x556310 SAVE_AllocBlock buffer format (not decoded) |
| Scripting | SCMD interpreter 0x57CE50 ScriptExec_Interpret **V**, state/thread functions 0x57B560 ScriptObject_Run / 0x57C830 ScriptObject_ChangeState, `Ns*_ScriptType` native classes (RTTI) | `src/script/Vm.cpp` bounded VM + static-link fallback, `src/script/Script.cpp` natives | Opcode 0x65, collections, persistent sleeping fibers, the native binding table (runtime capture under Wine), the `Ns*_ScriptType` slots |
| Streaming | STREAM_PollLoadQueue 0x5C1DA0, portals 0x5CEC60 STREAM_PreStreamIn / 0x5D13E0 STREAM_HookUnitPortalsBySignal, level change 0x5DF8C0 GAMELOOP_RequestLevelChangeByName, unit look 0x5C7CA0 Unit_BlendNeighbourLooks | `src/game/Stream.cpp`, `src/game/World.cpp`, background loading | Load-queue priorities and the memory budget (only if hitches or ordering bugs appear) |
| Resource / asset loading | InitArchive 0x473840 **V**, RESOLVE section handlers, CDRM, relocations 0x54EC60 ResolveSection_ApplyRelocations | `src/cdc/`, `src/formats/`, `src/importer/` | Extern/resource relocation kinds (ROADMAP: unverified) |
| AI | `EnemyBehavior_*` / `EnemyState_*` RTTI, data 0x63C190 Enemy_Init, flank/patrol/investigate slots, bfx NavPower (library) | `src/game/ai/*` native state machine, own A* navigation | Decode the remaining behaviour slots (most uncited); compare planner choices with Wine traces |
| Cinematics | CINE decode 0x456580 CinematicHandlerImpl::ParseHeader / 0x457100 CinematicHandlerImpl::DecodeFrames, lights 0x454BD0 CinematicHandlerImpl::PoseInstance, cameras 0x455910 CinematicHandlerImpl::UpdateCamera | `src/cine/`, `src/app/game/Cinematic.cpp`, `src/video/` | Header +4 `alt` binding 0x4D12D0 UberObject_GetInstanceByIndex |
| Config / localisation | Registry_* (N-h/N-m), locals.bin 0x49A800 Locale_LoadLocalsBin | `src/config/`, `src/locale/`, Qt launcher | None |

## Open questions across subsystems

- 9 410 Unknown functions (1.24 MB) have no cited neighbour; entry points for them are the RTTI families (cdc UI,
  PDAMap, Screenshots, AsyncTaskManager) and the Win32 platform layer.
- Indirect and virtual calls are not resolved in the call graph, so dispatch-heavy systems (AI behaviours, UI
  widgets, script natives) look less connected than they are.
- The priority list (FUNCTION_DATABASE.md) puts large uncited functions next to animation (0x43F7F0 Anim_ApplyIKJointConstraint_guess), collision
  (0x46E460 Collision_CapsuleVsOBB, 0x47D850), game (0x6FAEB0 JumpTarget_BoxTest, 0x465780 Collision_BoxBoxCollide_guess, 0x43B870 AnimCrossfade_StepWindowMotion) and fx (0x526EF0 Render_SetupTextureStageMode, 0x538930 Fx_SampleIrradianceLighting_guess) at the top. They are
  callees of code we already follow, so they are where the next deviations are most likely to be found.
