# ou-launcher

Code: `src/launcher/main.cpp` (Qt 6 Widgets, no moc), `src/config` (shared config library `ou_config`), packaging in `packaging/`. GUI test: `tests/test_launcher_gui.cpp` (below).
Status labels: **observed** = run and seen; **inferred** = from the code, not exercised; **unknown**.

## What it does

The launcher is one window with six tabs and a bottom bar with **Save settings**, **Viewer** and **Play** (the default button).

| Tab | Function | Status |
|---|---|---|
| Game | Pick the game directory. Run the `ou_importer` scan in a worker thread, optionally hashing every file against the GOG hashdb. Show the detected build, `tru.exe` sha256/version, archive record counts and errors, hashdb results, and a verdict. Writes the full scan JSON to `$XDG_DATA_HOME/openunderworld/manifests/<exe-sha-prefix>.json`. Language; **Traversal** (Default (hand-written) / Chart (experimental): `game.traversal` `legacy` / `chart`, docs/re/PLAYER_CHART.md "Drive mode"); **Launch options** (`launcher.game_args`, below). | observed against the real GOG install (below); Traversal / Launch options: GUI test (observed) |
| Graphics | Renderer (Auto = Vulkan, else OpenGL / Vulkan / OpenGL 4.6), resolution plus presets, fullscreen, FOV, vsync, start level (`drm`, viewer only). Graphics: preset (Enhanced / Original (purist)), ray tracing (Auto: shadows on capable GPUs / Off / Shadows / Shadows + water reflections), RT quality (1/2/4 rays per pixel), RT profile (Quality (4K / 60) / Balanced (4K / 120) / High refresh (4K / 240), config `rt_profile`), culling (Off / Basic / Full, config `culling`), MSAA (preset default/1x/2x/4x/8x), sun shadows (preset default/on/off), shaders (original TRU / generic), brightness (0.50–2.00, 1.00 = neutral; like the original game's brightness option). The RT widgets are disabled with the Original preset (RT needs Enhanced; `rt` is then saved as `auto`, which resolves to off). Save validates the graphics block with `ou::config::resolve` and shows the error instead of saving a config the apps would reject. | GUI test (observed): RT widgets follow the preset, FSR widgets follow the upscaler, values saved, frame generation saved off without FSR, keys ou-game changed on disk adopted on Save |
| Controllers | Per-action control bindings including pause and the menu keys (table, Add input… capture of key / mouse / pad button / trigger, Clear, Reset all to defaults), mouse sensitivity, invert look Y / X, Move with / Look with (stick layout); validated on Save; adopts what ou-game's CONTROL / GAMEPAD CONFIGURATION wrote (docs/GAMEPLAY.md "Controls"). SDL3 gamepad list (`SDL_GetGamepads`: name, type, GUID) with Refresh. | GUI test (observed): capture of a key, Esc cancels, a back paddle of a virtual Steam Deck-style pad (SDL virtual joystick) captured, the virtual pad listed, sticks / invert X saved, unknown input refused on Save, Clear, Reset, Refresh. A physical pad: none attached |
| Saves | Back up `$XDG_DATA_HOME/openunderworld/saves` to `save-backups/<timestamp>/` (a second backup in the same second gets `-2`, never merging into the first). Restore a backup after first backing up the current saves as `<timestamp>-before-restore`; if that backup fails, nothing is deleted. Open folder. | GUI test (observed): backup twice, No / Yes on the confirmation, restore content, the `-before-restore` copy, Open save folder. `ou-game` writes `<slot>.ousave` and `<slot>.ousave.bak` there (docs/SAVES.md) |
| Diagnostics | Report with versions (launcher, Qt, SDL), OS/session, game and viewer paths, updater state, config, last scan summary, and the last 60 lines of the newest game/viewer log. Export to a text file (default `~/openunderworld-report-<time>.txt`; a failed write says so). Open logs folder. | GUI test (observed): refresh, newest log chosen, export through the file dialog, Open logs folder |
| Version & Updates | Version, updater-managed install, whether a release key is compiled in, changelog, enable switch, channel, manifest URL, Check / Download & install / Roll back / Restart (AppImage mode: the update is installed as `OpenUnderworld-<version>-x86_64.AppImage`, desktop entries follow, Restart starts the new file). Downloads stream to disk and resume after a drop; progress shows in the status line; the three buttons are disabled while one runs. See `docs/UPDATES.md`. | GUI test (observed): check, dropped + resumed download, install, Restart shown, Play through the new AppImage, rollback, disable; install-root mode with Viewer, a second update, Up to date, rollback. Earlier: clicked on Xvfb 2026-10-30 against local HTTPS (docs/UPDATES.md) |

**Play** saves the config, then starts `ou-game --config <config.json>` followed by the **Launch options** detached; it refuses to start until a game directory is set. Launch options work like Steam's: extra ou-game arguments (`ou-game --help`), split like a shell command line (single or double quotes group words, e.g. `--no-movies --time-of-day night --spawn '100, 200, 300'`), appended after `--config` so they override the config's values for that run; they are not passed to the Viewer, whose flags differ. The final command line shows in the status line and is the first line of the log (`launcher: …`). Without `--level`, ou-game opens the main menu, where New Game starts chapter 0. **Viewer** does the same with `ou-viewer --config <config.json>` (debug fly camera over `drm`). stdout and stderr go to `$XDG_STATE_HOME/openunderworld/logs/game-<timestamp>.log` / `viewer-<timestamp>.log`. Inside the AppImage it runs `$APPIMAGE game|viewer --config <config.json>`, so after an in-place update Play starts the new version even before Restart (the running launcher's own mount still holds the old binaries). Otherwise each binary is looked up in this order:
1. `install/current/bin/ou-game` / `ou-viewer` (the updater-managed copy)
2. next to the launcher binary
3. `$PATH`

Play/Viewer are exercised by the GUI test with stand-in executables: Play with no game directory refuses; Play in AppImage mode runs `<updated AppImage> game --config <file>`; Viewer in install-root mode runs `install/current/bin/ou-viewer --config <file>` (observed).

### GUI test

`launcher_gui_tests` (ctest, offscreen) includes `main.cpp` (its `main` is compiled out with `OU_LAUNCHER_NO_MAIN`) and drives a real `Launcher` through its widgets: clicks buttons, picks combo items, sends key events to the capture dialog, answers the message box and file dialog, intercepts `QDesktopServices` file URLs. It uses private XDG directories in `/tmp`, a test key and a local file-backed transport (no network); the real install is scanned when `OU_GAME_DIR` is set. Tests: `ImportScanDetectsAndValidates`, `GraphicsSettingsSaveAndAdoptGameChanges`, `HandEditsSurviveTraversalAndLaunchOptions`, `ControlsCaptureClearResetAndValidate`, `SavesBackupAndRestore`, `DiagnosticsReportExportAndLogs`, `AppImageUpdateCheckInstallResumeRollback`, `InstallRootUpdateViewerAndRollback`. Page screenshots:

```
OU_LAUNCHER_SHOTS=/tmp/shots OU_GAME_DIR="/path/to/Tomb Raider Underworld" build/launcher_gui_tests
```

Bugs it found and fixed (2026-11-06): Restore read the selected item after `listBackups()` had deleted it (use after free); Restore deleted the saves even when the safety backup failed; two backups in one second merged into one directory; the report export defaulted to the launcher's working directory and claimed success on a failed write; the update buttons could start a second update while one ran, and showed no progress; in AppImage mode the changelog said "no updater-managed version installed".

Startup runs `ou::update::recover()` on the install root, so an interrupted update swap is repaired before anything else happens.

Never touched: the game directory (the scan is read-only) and the original game's own saves. No root is needed. All state lives under the XDG directories.

## Config file

`$XDG_CONFIG_HOME/openunderworld/config.json` (default `~/.config/openunderworld/config.json`). It is written atomically (temp file + rename).

Editing it by hand is safe while the launcher or the game runs. **Save settings** (and Play / Viewer, which save first) writes only the settings changed in the launcher since it loaded or last saved the file, into the file as it is on disk at that moment (`config::saveChanges`): keys changed by hand, by ou-game's menus or by another launcher, and keys the launcher does not know, stay as they are, and the launcher's widgets then show the file's values. A file that is not valid JSON, or that would not load after the change, is left untouched and the status line says why ("Not saved (config.json left as it is): …"). Closing the launcher writes nothing. ou-game's in-game menus (GAME OPTIONS, AUDIO/VISUAL incl. language and graphics, CONTROL / GAMEPAD CONFIGURATION, PLAYER TAILORING, brightness) write the same way: only what the menus changed; `game.traversal` has no menu and is never written by the game (`--traversal` applies to one run). Covered by `Config.SaveChangesKeepsEditsMadeElsewhere` and the GUI test `HandEditsSurviveTraversalAndLaunchOptions`.

```json
{
  "game_dir": "/path/to/Tomb Raider Underworld",
  "drm": "pc-w\\lara.drm",
  "renderer": "auto",
  "width": 1280, "height": 720, "fullscreen": false, "fov": 70.0, "vsync": true,
  "updates": {"enabled": true, "channel": "stable", "manifest_url": "https://github.com/sergen213/openunderworld/releases/latest/download/manifest.json"},
  "graphics": {"preset": "enhanced", "msaa": 0, "rt": "auto", "rt_quality": "medium", "rt_profile": "quality", "brightness": 1.0},
  "game": {"traversal": "legacy", "camera": "assisted"},
  "launcher": {"game_args": "--no-movies"}
}
```

Loading rules:
- Unknown keys are ignored (and kept in the file by the launcher and the game), and missing keys keep their defaults.
- `graphics.culling`: `off`, `basic` (default) or `full`; anything else is an error. Launcher row "Culling", flag `--culling`. `basic` leaves out meshes outside the camera's view, farther than `graphics.cull_distance` world units (default 0 = no limit, `--cull-distance`) or smaller than `graphics.cull_pixels` pixels (unset = 1 with the Enhanced preset, 0 = no limit with Original, `--cull-pixels`); `full` adds occlusion, triangle-cluster and triangle culling where the renderer has them (OpenGL: occlusion queries, only while ambient occlusion is on; no faster than `basic` in the levels measured). The two limits must be within 0..1000000.
- `graphics.rt_profile`: `quality` (default), `balanced` or `high_refresh`; anything else is an error. Ray-tracing budget tier. `quality` targets 4K / 60 Hz (ray-traced work up to about 6 ms per frame), `balanced` 4K / 120 Hz (about 2.8 ms), `high_refresh` 4K / 240 Hz (about 1 ms). Lower tiers trace fewer rays and update the GI probe volume less often; no feature is silently switched off.
- `game.traversal`: `legacy` (default, the hand-written controller) or `chart` (Lara's lara.drm state chart, experimental); anything else is an error.
- `game.camera`: `assisted` (default) or `original`; anything else is an error. On foot, a camera that a wall holds close in front of Lara (turned to face her in a narrow room, where she is no longer drawn) turns back behind her by itself once she stands with both sticks at rest for a second and there is more room behind her (once per rest; any input or a drawn weapon ends it); `original` leaves it there until she moves, as the original game does ([GAMEPLAY.md](GAMEPLAY.md) "Camera"). `ou-game --camera-rule assisted|original` overrides it for one run; scripted runs (`--input-script`, `--replay-input`, `--autopilot`, `--self-test`) use `original` unless told. No menu or launcher control yet.
- `launcher.game_args`: the launcher's Launch options (a string; only the launcher reads it). To play any single cutscene, see [CUTSCENES.md](CUTSCENES.md).
- `fov`: the play camera's vertical field of view in degrees. Absent = the preset's: `original` 45° (tru.exe's), `enhanced` 60°; it is written only once the player picks one. A saved 60 counts as absent, because configs written by earlier versions always held the old default 60.
- A bad `renderer` (`auto` | `opengl` | `vulkan`), size, FOV or graphics value is an error.

Defaults (best look out of the box): `renderer` `auto` = Vulkan, falling back to OpenGL with a note on stderr when Vulkan is unavailable; preset `enhanced` = 4x MSAA + sun shadow map + TRU's translated shaders, FXAA and HDR off (the HDR tonemap compresses the original shaders' LDR output); `rt` `auto` = ray-traced sun shadows on Vulkan devices with ray queries (off with the `original` preset); `brightness` 1.0 = neutral (post-pass gamma `out = in^(1/brightness)`, 0.5–2.0). `msaa` 0 and absent `shadows`/`fxaa`/`hdr`/`original_shaders` mean "preset default". The `original` preset is the purist option: no MSAA, no shadow map, no post, no RT.

`ou-game --config FILE` and `ou-viewer --config FILE` apply the file first, wherever the flag appears, so explicit flags such as `--width`, `--renderer`, `--preset`, `--rt` or `--brightness` override it. Covered by the `Config.RoundTripAndDefaults` and `Config.GraphicsPresets` tests.

## Command line

```
ou-launcher [--config FILE] [--game-dir DIR] [--tab N] [--scan] [--grab out.png] [--self-test] [--check-update] [--update]
```

- `--game-dir`: overrides the configured directory for this session only; it is saved only by Save settings.
- `--scan`: starts the import scan immediately.
- `--grab`: saves a PNG of the window (after the scan, if `--scan` is given) and quits.
- `--self-test`: builds the UI, processes events once and exits. It is the ctest `launcher_self_test`, run with `QT_QPA_PLATFORM=offscreen`.
- `--check-update` / `--update`: headless updater using the config's update settings. Prints one result line and exits 0, or prints `Update failed: …` and exits 1. `--check-update` never writes anything. Inside an AppImage, `--update` replaces the AppImage itself (docs/UPDATES.md). Without a display, set `QT_QPA_PLATFORM=offscreen`.

When run from the AppImage (`$APPIMAGE` set), the Version & Updates tab updates and rolls back the AppImage file. **Play** and **Viewer** start the bundled `ou-game` / `ou-viewer` and ignore the install root.

## Verification (2026-10-18)

- **Live Wayland session (observed).** `ou-launcher --game-dir "/path/to/Tomb Raider Underworld" --scan`, captured with `spectacle -b -n -a`.
- `ou-viewer --config` (observed): a config with `drm "pc-w\\lara.drm"`, 800×450, FOV 70, vsync off rendered Lara with overlay "vFOV 70.0", "vsync off", 1120×630 framebuffer (HiDPI 1.4×).
- `launcher_self_test` (`--self-test`, offscreen, LSan on): exit 0 (observed).
  - The Game tab showed: "VALIDATION: OK", build "GOG 1900745791 (buildId 58082205556264096)", tru.exe sha256 `1fdbd345…`, file version 1.1.0.0, PE timestamp 2008-12-16T17:31:02Z, 37 files, bigfile 7339 records in 4 parts with 0 errors, patch 9 records, scan 0.5 s.
  - One warning: the GOG hashdb lists `add\gameux.cmd`, which is absent from the install. This matches `docs/formats/INVENTORY.md`.
  - Hash-every-file mode was not run from the launcher in this session. `ou-import` measured it earlier: 23/24 entries match and none mismatch (INVENTORY.md).
- **Other tabs (observed).** Captured with `--grab` on the live session: Graphics, Controllers, Diagnostics, Version & Updates.

## Packaging

- `cmake --install` installs `ou-game`, `ou-viewer`, `ou-launcher` (when Qt 6 is found), `ou-movie`, `ou-audio`, `ou-import`, `ou-asset`, `ou-text` and `ou-sign` to `bin/`, `packaging/openunderworld.desktop` to `share/applications/`, and `packaging/openunderworld.svg` (original artwork) to `share/icons/hicolor/scalable/apps/`.
- `packaging/PKGBUILD` builds `openunderworld-git` from the working tree: `cd packaging && makepkg`. Install the result yourself with `pacman -U`. Observed 2026-10-18: `makepkg -f` built `openunderworld-git-0.1.0.r12.g12a8f56-1`; `check()` passed 71/71 ctest; `package()` installed the 5 binaries, the .desktop file and the icon. The artifacts were then deleted. `makepkg -i` was not run.
- `.github/workflows/ci.yml` runs on an `archlinux:latest` container. It does a Debug + ASan/UBSan build and runs ctest; real-data tests skip, display tests exit 77, Qt runs offscreen, and `OU_DISABLE_UPDATES=1` is set. It finishes with a `makepkg --nodeps` package build. It is green on GitHub (observed 2026-10-18).
- AppImage and signed GitHub releases: see `docs/RELEASING.md`.
