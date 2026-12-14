#pragma once

#include <filesystem>
#include <string>

namespace ou::app {
bool suiteOutput(const std::filesystem::path& path);
int runSuite(const std::filesystem::path& gameDir, const std::filesystem::path& output, bool puzzles,
             const std::string& rate, const std::string& renderer, const std::string& rt);
} // namespace ou::app
