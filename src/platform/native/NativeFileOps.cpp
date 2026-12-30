#include "core/Platform.h"

#include <chrono>
#include <cstdio>
#include <thread>

#ifdef _WIN32
#  define NOMINMAX
#  include <io.h>
#  include <windows.h>
#else
#  include <unistd.h>
#endif

namespace Platform {

bool replaceFileAtomically(const std::filesystem::path& source,
                           const std::filesystem::path& destination,
                           std::error_code& error) {
#if defined(_WIN32)
    // Readers can briefly deny deletion on Windows. Keep the replacement
    // atomic and bound the wait; never delete the destination to make room.
    constexpr int maximumRetries = 7;
    for (int attempt = 0;; ++attempt) {
        if (MoveFileExW(source.c_str(), destination.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            error.clear();
            return true;
        }
        const DWORD failure = GetLastError();
        const bool transient = failure == ERROR_ACCESS_DENIED ||
            failure == ERROR_SHARING_VIOLATION || failure == ERROR_LOCK_VIOLATION;
        if (!transient || attempt == maximumRetries) {
            error = std::error_code(static_cast<int>(failure), std::system_category());
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10 * (attempt + 1)));
    }
#else
    std::filesystem::rename(source, destination, error);
    return !error;
#endif
}

bool stdoutSupportsColor() {
#if defined(_WIN32)
    if (!_isatty(_fileno(stdout))) return false;
    const HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (handle == INVALID_HANDLE_VALUE || !GetConsoleMode(handle, &mode)) return false;
    return SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
#else
    return isatty(fileno(stdout)) != 0;
#endif
}

bool localTime(std::time_t value, std::tm& result) {
#if defined(_WIN32)
    return localtime_s(&result, &value) == 0;
#else
    return localtime_r(&value, &result) != nullptr;
#endif
}

} // namespace Platform
