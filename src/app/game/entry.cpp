// ou-game's entry: the host loop is app::gameMain (main.cpp, library ou_game_app), here without editor hooks.
// `ou-game --editor ...` starts the editor instead (openunderworld-editor's ou-editor: the same loop with its hooks).
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <vector>

#include <unistd.h>

#include "app/game/EditorHooks.hpp"

int main(int argc, char** argv) {
    std::vector<char*> args{const_cast<char*>("ou-editor")};
    bool editor = false;
    for (int i = 1; i < argc; ++i)
        if (std::string_view(argv[i]) == "--editor") editor = true;
        else args.push_back(argv[i]);
    if (!editor) return ou::app::gameMain(argc, argv, nullptr);
    args.push_back(nullptr);
    // ou-editor next to this binary (an install, an AppImage, a build tree), else on PATH
    std::error_code ec;
    const auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec)
        if (const auto beside = self.parent_path() / "ou-editor"; access(beside.c_str(), X_OK) == 0) {
            execv(beside.c_str(), args.data());
            std::fprintf(stderr, "ou-game: --editor: cannot run %s: %s\n", beside.c_str(), std::strerror(errno));
            return 1;
        }
    execvp("ou-editor", args.data());
    std::fprintf(stderr, "ou-game: --editor: the OpenUnderworld Editor (ou-editor) is not installed: not next to %s and not on PATH (%s)\n",
                 ec ? "ou-game" : self.c_str(), std::strerror(errno));
    return 1;
}
