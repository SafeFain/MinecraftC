#pragma once
#include <cstdint>
#include <future>
#include <vector>

namespace Platform {
struct SkinFile {
    enum class Status { Selected, Cancelled, Unavailable, Failed };
    Status status=Status::Cancelled;
    std::vector<uint8_t> bytes;
};
// No menu pointer crosses the platform callback. Closing a menu drops its future.
std::future<SkinFile> pickSkin();
}
