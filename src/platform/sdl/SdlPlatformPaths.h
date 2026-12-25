#pragma once

#include <filesystem>

namespace platform::sdl {
std::filesystem::path reportDirectory(const std::filesystem::path& fallback);
std::filesystem::path preferencePath();
}

