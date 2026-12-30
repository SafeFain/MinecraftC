#pragma once

#include <cstdint>

#include "world/MeshDevice.h"

struct RenderTextureHandle {
    uint32_t value = 0;
    explicit operator bool() const { return value != 0; }
    friend bool operator==(RenderTextureHandle a, RenderTextureHandle b) {
        return a.value == b.value;
    }
};

struct RenderMaterialHandle {
    uint32_t value = 0;
    explicit operator bool() const { return value != 0; }
    friend bool operator==(RenderMaterialHandle a, RenderMaterialHandle b) {
        return a.value == b.value;
    }
};
