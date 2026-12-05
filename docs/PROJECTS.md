# Installed projects and packages (game side)

Editor projects reach the game three ways: `--project DIR` (docs/EDITOR_HOOKS.md), the **installed list** and the active choice,
and `.ouproject` packages. Code: `src/project/Package.{hpp,cpp}` (library `ou_project`, no Qt, no editor); tool `ou-project`;
the launcher's **Projects** tab.

- **Installed list**: copies under `$XDG_DATA_HOME/openunderworld/projects/<id>/` (never the game folder), each with the project's
  files and an `install.json` (source, time, game fingerprint). A copy, not a pointer: the game does not depend on a folder an
  editor can move, and a package imported by the launcher has no other source.
- **Active project**: `launcher.active_project` in the config (an installed id; `Config::activeProject`). `ou-game --config FILE`
  plays it. `--project DIR` wins, `--no-project` ignores it, empty = the unmodified game; an id that is not installed any more
  warns (stderr and on screen) and plays unmodified. Plain `ou-game` without `--config` is unchanged.
- **In game**: `PROJECT: <name>` in the corner of every menu screen while a project plays; each save slot shows `[<project>]`
  (`[ANOTHER PROJECT]` / `[NO PROJECT]` when it differs from the active one) and a load of such a save is refused with a message
  (it only warns under `--project-watch`). Saves already recorded the project's id (docs/EDITOR_HOOKS.md).
- **Package** (`.ouproject`): ZIP with `ou-package.json` (schema, format 1, name, author, description, versions, game fingerprint,
  per-file size and SHA-256). Import refuses hostile names, links, size bombs, wrong hashes, newer formats and destinations in the
  game folder; warns when `tru.exe` differs. Details: the editor's docs/packages.md.
- **`ou-project`**: `list | import FILE | export DIR FILE | verify FILE | install DIR | activate ID | clear | remove ID`, `--config FILE`
  first; the game folder (only read) comes from the config or `$OU_GAME_DIR`.
- **Launcher** tab *Projects* (last tab, so the others keep their `--tab` numbers): list with thumbnail, name, version, author, size,
  `[ACTIVE]`; Launch with it, Make active, No project, Remove…, Open folder, Import package…; a warning line when a project was made
  for other game data.

Tests: `ou_project_tests` (round trip, hostile packages, installs), `launcher_gui_tests` (`ProjectsImportActivateAndRemove`),
`ou_update_tests` (the config key), and the editor repository's `editor_install_share`.
