#include "renderer/backend/vulkan/VulkanIndexRebase.h"
#include "renderer/backend/vulkan/VulkanChunkGeometry.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void checkChunkPacking() {
    std::array<uint32_t, 12> data{0, 65535, 2, 3, 4, 5, 6, 7, 8, 0, 65535, 2};
    auto layout = vkp::chunkIndexLayout(data, 3, 9, 9, 3);
    require(layout.shadowFirst == 0 && layout.count == 9 && layout.narrow &&
            layout.byteSize() == 20, "shared range, uint16 limit or copy padding changed");
    std::vector<uint8_t> bytes;
    layout.encode(data, bytes);
    for (size_t i = 0; i < layout.count; ++i) {
        uint16_t value;
        std::memcpy(&value, bytes.data() + i * sizeof(value), sizeof(value));
        require(value == data[i], "packed index changed");
    }
    data[11] = 1;
    layout = vkp::chunkIndexLayout(data, 3, 9, 9, 3);
    require(layout.shadowFirst == 9 && layout.count == 12 && layout.narrow,
            "different shadow casters shared opaque geometry");
    data[7] = 65536;
    layout = vkp::chunkIndexLayout(data, 3, 9, 9, 3);
    layout.encode(data, bytes);
    require(!layout.narrow && bytes.size() == sizeof(data) &&
            std::memcmp(bytes.data(), data.data(), bytes.size()) == 0,
            "wide translucent index truncated");
    data[11] = 2;
    require(vkp::chunkIndexLayout(data, 3, 12, 9, 3).count == 12,
            "alias cut off a live range");
    require(vkp::chunkIndexLayout(data, 3, 9, 9, 0).count == 12,
            "shadow-free mesh lost indices");
}

void checkChunkSections() {
    struct Vertex { float px, py, pz; };
    const std::array<Vertex, 6> vertices{{
        {0, -48, .5f}, {0, 0, .5f}, {0, 48, .5f},
        {1.08f, 16, .5f}, {0, 32, -.5f}, {0, 64, .5f}}};
    vkp::ChunkSections sections;
    using Ranges = std::vector<std::pair<uint32_t, uint32_t>>;
    const auto visible = [&](const std::vector<uint32_t>& indices, glm::mat4 mvp,
                             float padding = 0.01f) {
        sections.build(vertices, indices);
        Ranges draws;
        sections.draw(mvp, static_cast<uint32_t>(indices.size()), padding,
            [&](uint32_t start, uint32_t count) { draws.emplace_back(start, count); });
        return draws;
    };
    glm::mat4 camera(1);
    const std::vector<uint32_t> mixed{0,0,0, 1,1,1, 2,2,2};
    require(visible(mixed, camera) == Ranges{{3,3}}, "incorrect near section");
    glm::mat4 cascade(1);
    cascade[3].y = -48;
    require(visible(mixed, cascade) == Ranges{{6,3}}, "camera clipping leaked into shadow pass");
    require(visible({0,2,2}, camera) == Ranges{{0,3}}, "clipped a spanning greedy triangle");
    camera[3].y = -16;
    require(visible({3,3,3}, camera).empty() &&
            visible({3,3,3}, camera, .15f) == Ranges{{0,3}}, "lost swaying vegetation");
    camera[3].y = -32;
    require(visible({4,4,4}, camera).empty(), "Vulkan near plane ignored");
    camera[3].y = 0;
    std::vector<uint32_t> gap(780, 2);
    gap.insert(gap.begin(), {1,1,1});
    gap.insert(gap.end(), {1,1,1});
    require(visible(gap, camera) == Ranges{{0,3},{783,3}}, "visible runs reordered");
    require(visible({1,1,1, 5,5,5, 1,1,1}, camera) == Ranges{{0,9}},
            "small hidden gap generated an extra draw");
}
}

int main() {
    try {
        checkChunkPacking();
        checkChunkSections();
        require(rebaseVulkanIndex(0, 24) == 24,
                "zero index did not receive the vertex base");
        require(rebaseVulkanIndex(5, 24) == 29,
                "index was not rebased correctly");
        require(rebaseVulkanIndex(std::numeric_limits<uint32_t>::max(), 0) ==
                    std::numeric_limits<uint32_t>::max(),
                "zero vertex base changed the index");
        bool overflowed = false;
        try {
            (void)rebaseVulkanIndex(std::numeric_limits<uint32_t>::max(), 1);
        } catch (const std::overflow_error&) {
            overflowed = true;
        }
        require(overflowed, "rebased index overflow was not rejected");
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
