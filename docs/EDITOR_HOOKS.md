# Editor extension points

The OpenUnderworld Editor lives in its own repository (`openunderworld-editor`, which pins this repository as its
`engine` submodule). This repository only provides engine-side extension points the editor uses. They are opt-in: with
no editor attached the game behaves exactly as before (replays, goldens, self-tests unchanged), and `ou-game` links no
editor code or UI library.

| Extension point | Where | Purpose |
|---|---|---|
| `render::NativeUi`, `Renderer::nativeUi()`, `Renderer::withQueue()`, `FrameOptions::nativeUi` | `src/render/Renderer.hpp` | An app-side UI library draws through the backend's own API after the game UI |
| `FrameOptions::sceneRect` | `src/render/Renderer.hpp` | The scene renders into a sub-rectangle of the window (editor viewport panel) |
| `Renderer::setMeshTransform()` | `src/render/Renderer.hpp` | Move an uploaded mesh without re-sending vertices |
| `formats::UnitOverrides`, `setUnitOverrides()`, `loadOverrides()`, `parseOriginalUnit()` | `src/formats/Overrides.hpp` | Non-destructive edits of intros, IMF placements and unit lights, applied by `parseUnit` for every consumer |
| `script::Runtime::setPlacement()`, `game::World::setIntroPlacement()`, `World::reenterUnit()` | `src/script/Script.hpp`, `src/game/Game.hpp` | Move a placed instance in a running world; reload the current unit with new overrides |

The editor's architecture, audit and progress report are in the editor repository's `docs/`.

## Unit overrides

An override set is a map unit name → `formats::UnitOverrides` (per intro uid: position / rotation / scale / object id /
flags / `deleted`; per IMF index: new matrix plus the original it was made against; per unit-light index: the editable
values plus their originals; `added` intros with editor uids, `formats::isEditorUid`, bit `0x10000000`, optionally
copying an original intro). Edits are in the unit frame. The JSON form (one versioned document per unit,
`levels/<unit>.json` in an editor project) is described in `Overrides.hpp`; `loadOverrides(dir)` reads a directory.

A host publishes a set with `formats::setUnitOverrides(bigfile, set)` before the world loads (or then calls
`World::reenterUnit()`); `clearUnitOverrides()` removes it. The set is immutable and swapped atomically, so the
streaming worker may parse units at any time. `parseUnit` matches a unit by the fingerprint of its level section and
applies its overrides; with no set published it is the original parser alone (the game never publishes one).
`parseOriginalUnit` always returns the data's own values. Edits whose original record no longer matches are skipped
(`applyOverrides` returns the reasons).

Not covered yet: saves do not record the override set (`OverrideRegistry::version` distinguishes sets for that);
an editor intro must not be a reward urn (born uids keep only the parent's low 24 bits).

## Live placement edits

`World::setIntroPlacement(unit, uid, pos, rot, scale)` moves a loaded intro now: its script object
(`Runtime::setPlacement`) and colliders (rebuilt at once, hinge angles kept), the unit's intro marker, checkpoint and
pickup records. It returns the new world matrix for the meshes tagged `@intro <uid>` (the host moves them,
`Renderer::setMeshTransform`) and flags `needsReenter` with a reason when runtime state built at load cannot follow
(loose or jointed bodies, grapple targets, breakables, bikes, bends, enemies, urn births): the host writes the edit
to the overrides and calls `World::reenterUnit()`, which reloads the current unit with Lara and the camera orbit kept
(the host drops its own cached unit scenes first). Scale reaches only the render matrix.
