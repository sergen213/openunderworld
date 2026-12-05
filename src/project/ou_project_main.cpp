// ou-project: the game's installed projects and .ouproject packages from a shell (docs/PROJECTS.md). The launcher's
// Projects page does the same through Qt; this is for scripts, tests and a machine without the editor or a display.
#include "config/Config.hpp"
#include "project/Package.hpp"

#include <cstdio>
#include <cstring>
#include <exception>

namespace {
namespace fs = std::filesystem;
namespace pj = ou::project;

int usage() {
    std::fputs("usage: ou-project [--config FILE] COMMAND\n"
               "  list                       installed projects (* = active)\n"
               "  import FILE.ouproject      install a package\n"
               "  export DIR FILE.ouproject  package a project folder\n"
               "  verify FILE.ouproject      check a package without unpacking\n"
               "  install DIR                copy a project folder into the installed list (or update its copy)\n"
               "  activate ID | clear        choose the project ou-game plays\n"
               "  remove ID                  delete an installed project\n"
               "The game folder is the config's game_dir (or $OU_GAME_DIR); it is only read.\n", stderr);
    return 2;
}
} // namespace

int main(int argc, char** argv) {
    try {
        fs::path configPath = ou::config::defaultConfigPath();
        int i = 1;
        if (i + 1 < argc && !std::strcmp(argv[i], "--config")) configPath = argv[i + 1], i += 2;
        if (i >= argc) return usage();
        const std::string cmd = argv[i++];
        const int n = argc - i;
        ou::config::Config cfg = fs::exists(configPath) ? ou::config::load(configPath) : ou::config::Config{};
        fs::path game = cfg.gameDir;
        if (game.empty())
            if (const char* g = std::getenv("OU_GAME_DIR")) game = g;
        const auto setActive = [&](const std::string& id) {
            auto edited = cfg;
            edited.activeProject = id;
            ou::config::saveChanges(configPath, cfg, edited);
        };
        if (cmd == "list" && n == 0) {
            for (const auto& p : pj::installed())
                std::printf("%c %s\t%s\t%s\t%llu bytes%s%s\n", p.id == cfg.activeProject ? '*' : ' ', p.id.c_str(), p.name.c_str(), p.author.c_str(),
                            (unsigned long long)p.bytes, p.problem.empty() ? "" : "\tPROBLEM: ", p.problem.c_str());
        } else if (cmd == "import" && n == 1) {
            const auto r = pj::installPackage(argv[i], game);
            for (const auto& w : r.warnings) std::fprintf(stderr, "warning: %s\n", w.c_str());
            std::printf("%s\n", r.dir.filename().string().c_str());
        } else if (cmd == "export" && n == 2) {
            const auto m = pj::exportPackage(argv[i], argv[i + 1], game, OU_VERSION, "");
            std::printf("%zu files\n", m.files.size());
        } else if (cmd == "verify" && n == 1) {
            const auto m = pj::inspectPackage(argv[i]);
            std::printf("%s: %zu files, format %d, game %s\n", m.name.c_str(), m.files.size(), m.format, m.gameFingerprint.substr(0, 12).c_str());
        } else if (cmd == "install" && n == 1) {
            bool updated = false;
            const auto p = pj::installProject(argv[i], game, &updated);
            std::printf("%s%s\n", p.id.c_str(), updated ? " (updated)" : "");
        } else if (cmd == "activate" && n == 1) {
            if (!pj::activeDir(argv[i])) throw std::runtime_error(std::string("no usable installed project ") + argv[i]);
            setActive(argv[i]);
        } else if (cmd == "clear" && n == 0) {
            setActive("");
        } else if (cmd == "remove" && n == 1) {
            pj::removeInstalled(argv[i]);
            if (cfg.activeProject == argv[i]) setActive("");
        } else {
            return usage();
        }
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ou-project: %s\n", e.what());
        return 1;
    }
}
