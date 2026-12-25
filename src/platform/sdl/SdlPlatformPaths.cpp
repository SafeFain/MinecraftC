#include "platform/sdl/SdlPlatformPaths.h"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_system.h>

#include <stdexcept>

namespace platform::sdl {
std::filesystem::path reportDirectory(const std::filesystem::path& fallback) {
#if defined(SDL_PLATFORM_ANDROID)
    if (const auto path=SDL_GetAndroidExternalStoragePath())
        return std::filesystem::u8path(path)/"performance";
#elif defined(SDL_PLATFORM_IOS)
    if (const auto path=SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS))
        return std::filesystem::u8path(path)/"performance";
#endif
    return fallback/"performance";
}
std::filesystem::path preferencePath() {
    char* preferred = SDL_GetPrefPath("SafeFain", "MinecraftC");
    if (!preferred)
        throw std::runtime_error("Cannot determine application data directory");
    const std::filesystem::path result = std::filesystem::u8path(preferred);
    SDL_free(preferred);
    return result;
}
} // namespace platform::sdl

