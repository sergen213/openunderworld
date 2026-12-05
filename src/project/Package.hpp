// Editor projects as the game side handles them (docs/PROJECTS.md): the installed list, the .ouproject package and the
// game-data fingerprint. No editor code in here: the game launcher, `ou-project` and the editor use the same functions,
// so a package can be imported and played without the editor installed.
//
// Installed projects are COPIES under $XDG_DATA_HOME/openunderworld/projects/<id>/ (never in the game folder): a project
// folder the editor later moves or deletes cannot break the game, and the folder holds exactly what the game reads.
// `install.json` beside project.json records where it came from; the editor's "Update installed copy" replaces the copy
// from its source. The active one is the config's launcher.active_project (that <id>).
//
// A package is a ZIP (stored / deflate, no ZIP64) of the project's files at their project-relative paths plus
// `ou-package.json` (schema "ou-project-package", format version, name, author, description, engine / editor version,
// the game-data fingerprint it was made for and every file's size and SHA-256). Which top-level entries of a project go
// in is the one list kProjectEntries in Package.cpp: a new project section adds a line there.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ou::project {

namespace fs = std::filesystem;

inline constexpr int kPackageFormat = 1;
inline constexpr const char* kPackageSchema = "ou-project-package";
inline constexpr const char* kPackageExtension = ".ouproject";

struct FileEntry {
    std::string path; // project-relative, '/' separated
    uint64_t size = 0;
    std::string sha256; // lowercase hex
};

struct Manifest {
    int format = kPackageFormat;
    std::string name, author, description, version;
    std::string engineVersion, editorVersion;
    std::string gameFingerprint; // sha256 of the game's tru.exe the project was made for ("" unknown)
    std::vector<FileEntry> files;
};

struct Info { // an installed project, or a project folder, as the lists show it
    fs::path dir;
    std::string id; // the folder's name under projectsDir()
    std::string name, author, description, version;
    uint64_t bytes = 0;
    fs::path thumbnail; // the newest image in screenshots/ ("" none)
    std::string gameFingerprint, source;
    std::string problem; // "" = a usable project
};

fs::path projectsDir(); // $XDG_DATA_HOME/openunderworld/projects

// sha256 of <gameDir>/tru.exe ("" when there is none): what a package records and compares.
std::string gameFingerprint(const fs::path& gameDir);

// The project in `dir` as listed (problem set when project.json is missing or not an editor project).
Info readInfo(const fs::path& dir);
// Every installed project, by name.
std::vector<Info> installed();
// The installed project `id` ("" / unknown: none).
std::optional<Info> installedById(const std::string& id);

// Why `dir` cannot receive a project ("" = it can): relative, inside the game directory, already exists.
std::string destinationProblem(const fs::path& dir, const fs::path& gameDir);

// ---- packages ----
// Writes `projectDir` as a package at `file` (a temporary file, read back and checked, then renamed; an existing file
// kept as .bak). Throws std::runtime_error. `engineVersion` / `editorVersion` are recorded.
Manifest exportPackage(const fs::path& projectDir, const fs::path& file, const fs::path& gameDir, const std::string& engineVersion,
                       const std::string& editorVersion);
// Reads the package's manifest and checks its structure and every entry name (nothing is extracted). Throws.
Manifest inspectPackage(const fs::path& file);

struct Imported {
    fs::path dir;
    Manifest manifest;
    std::vector<std::string> warnings; // e.g. made for another game's data
};
// Unpacks `file` into the new folder `dest` (refused like a New Project: relative, inside the game directory, existing).
// Every entry name is checked (no absolute or ".." or backslash names, no symlinks or devices, no duplicates), sizes are
// capped by the declared ones and by hard limits, every file's SHA-256 is verified, and the folder appears complete or
// not at all. Throws std::runtime_error with the reason.
Imported importPackage(const fs::path& file, const fs::path& dest, const fs::path& gameDir);
// importPackage into projectsDir()/<name>, a new id when that exists.
Imported installPackage(const fs::path& file, const fs::path& gameDir);

// ---- installed copies ----
// Copies the project folder's files (kProjectEntries) into the installed list as a new entry, or over the one made from
// the same source before ("Update installed copy"): `updated` tells which. Returns the installed project.
Info installProject(const fs::path& projectDir, const fs::path& gameDir, bool* updated = nullptr);
// The installed copy made from `projectDir`, if any.
std::optional<Info> installedFrom(const fs::path& projectDir);
// Deletes an installed project (only a folder directly under projectsDir()). Throws.
void removeInstalled(const std::string& id);

// ---- the active project (config launcher.active_project) ----
// The installed project's folder named by `id` when it exists and is usable: "" id or none = the unmodified game.
std::optional<fs::path> activeDir(const std::string& id);

} // namespace ou::project
