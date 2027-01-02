#pragma once

#include "Config.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace vkp {

// The CPU mesh always keeps all three logical ranges. Only a matching,
// trailing shadow range may be omitted from the device allocation.
struct ChunkIndexLayout {
    uint32_t count;
    uint32_t shadowFirst;
    bool narrow;

    size_t byteSize() const {
        const size_t bytes = size_t(count) * (narrow ? sizeof(uint16_t) : sizeof(uint32_t));
        return (bytes + 3) & ~size_t{3}; // VkBufferCopy alignment, including odd counts.
    }

    void encode(std::span<const uint32_t> source, std::vector<uint8_t>& bytes) const {
        bytes.resize(byteSize());
        if (!narrow) {
            std::memcpy(bytes.data(), source.data(), byteSize());
            return;
        }
        for (size_t i = 0; i < count; ++i) {
            const auto index = static_cast<uint16_t>(source[i]);
            std::memcpy(bytes.data() + i * sizeof(index), &index, sizeof(index));
        }
    }
};

inline ChunkIndexLayout chunkIndexLayout(std::span<const uint32_t> indices,
        size_t opaque, size_t translucentEnd, size_t shadowFirst, size_t shadowCount) {
    const bool alias = shadowCount != 0 && shadowCount == opaque &&
        shadowFirst >= opaque && shadowFirst >= translucentEnd &&
        shadowFirst <= indices.size() && indices.size() - shadowFirst == shadowCount &&
        std::equal(indices.begin(), indices.begin() + opaque, indices.begin() + shadowFirst);
    const size_t count = alias ? shadowFirst : indices.size();
    const bool narrow = std::all_of(indices.begin(), indices.begin() + count,
        [](uint32_t i) { return i <= std::numeric_limits<uint16_t>::max(); });
    return {static_cast<uint32_t>(count), alias ? 0u : static_cast<uint32_t>(shadowFirst), narrow};
}

// Keep triangle order, including ties at the same depth. A section owns
// whole triangles, so a tall greedy quad can extend outside its nominal slab.
class ChunkSections {
    static constexpr int height = 16;
    static constexpr int slots = (Config::CHUNK_SIZE_Y + height - 1) / height;
    static_assert(slots <= 32);
    struct Bounds {
        glm::vec3 lo{std::numeric_limits<float>::max()};
        glm::vec3 hi{std::numeric_limits<float>::lowest()};
        uint32_t bit = 0;
    };
    struct Run { uint32_t bit, end; };
    std::vector<Bounds> bounds;
    std::vector<Run> runs;

public:
    template<class Vertices>
    void build(const Vertices& vertices, std::span<const uint32_t> indices) {
        bounds.clear();
        runs.clear();
        if (indices.empty() || indices.size() % 3 != 0) return;
        std::array<Bounds, slots> slabs{};
        for (size_t i = 0; i < indices.size(); i += 3) {
            if (std::max({indices[i], indices[i+1], indices[i+2]}) >= vertices.size())
                throw std::invalid_argument("Chunk triangle exceeds vertex array");
            const float y = vertices[indices[i]].py;
            const int slot = int(std::clamp(y - Config::WORLD_MIN_Y, 0.f,
                float(Config::CHUNK_SIZE_Y - 1))) / height;
            Bounds& box = slabs[slot];
            box.bit = 1u << slot;
            for (size_t k = i; k < i + 3; ++k) {
                const auto& v = vertices[indices[k]];
                const glm::vec3 p(v.px, v.py, v.pz);
                box.lo = glm::min(box.lo, p);
                box.hi = glm::max(box.hi, p);
            }
            if (runs.empty() || runs.back().bit != box.bit)
                runs.push_back({box.bit, 0});
            runs.back().end = static_cast<uint32_t>(i + 3);
        }
        for (const auto& box : slabs)
            if (box.bit) bounds.push_back(box);
    }

    template<class Draw>
    void draw(const glm::mat4& mvp, uint32_t count, float padding, Draw emit) const {
        if (runs.empty() || runs.back().end != count) {
            emit(0, count);
            return;
        }
        const glm::mat4 r = glm::transpose(mvp);
        // Vulkan clips to [-w,w] in X/Y and [0,w] in Z. Test the support
        // corner of each box against the exact matrix sent to the shader.
        const glm::vec4 planes[]{r[3]+r[0], r[3]-r[0], r[3]+r[1],
                                 r[3]-r[1], r[2], r[3]-r[2]};
        uint32_t visible = 0, all = 0;
        for (const auto& box : bounds) {
            all |= box.bit;
            const glm::vec3 center = (box.lo + box.hi) * 0.5f;
            const glm::vec3 radius = (box.hi - box.lo) * 0.5f + glm::vec3(padding);
            bool outside = false;
            for (const auto& plane : planes) {
                const glm::vec3 normal(plane);
                if (glm::dot(normal, center) + plane.w +
                    glm::dot(glm::abs(normal), radius) < -0.0001f) {
                    outside = true;
                    break;
                }
            }
            if (!outside) visible |= box.bit;
        }
        if (!visible) return;
        if (visible == all) {
            emit(0, count);
            return;
        }
        // Bridge small hidden gaps to avoid trading a few triangles for
        // another driver call. Never bridge across a chunk or material.
        uint32_t start = 0, end = 0, cursor = 0;
        for (const auto& run : runs) {
            if (run.bit & visible) {
                if (!end || cursor - end >= 768) {
                    if (end) emit(start, end - start);
                    start = cursor;
                }
                end = run.end;
            }
            cursor = run.end;
        }
        if (end) emit(start, end - start);
    }
};

} // namespace vkp
