#pragma once

#include "renderer/StartupAnimation.h"

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace vkp {

constexpr bool presented(VkResult result) {
    return result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR;
}

// The startup pass needs only a color attachment. Palette batching avoids
// loading any shader, sampler, atlas or descriptor before the first frame.
inline void drawIsland(VkCommandBuffer command, VkExtent2D extent, bool srgb,
                       std::span<const uint8_t> pixels, double time) {
    constexpr int width = 96, height = 128;
    std::array<uint32_t, width * height> canvas{};
    const int bob = startup::hover(time);
    for (int layer = 0; layer < 4; ++layer) {
        const float progress = startup::progress(time, layer);
        if (progress <= 0) break;
        for (int y = 0; y < width; ++y) {
            if (layer == 3 && y > 40 + 48 * progress) break;
            for (int x = 0; x < width; ++x) {
                const auto* pixel = pixels.data() + 4 * ((layer * width + y) * width + x);
                if (!pixel[3]) continue;
                const int offset = layer == 3 ? 0 : startup::displacement(time, layer, x, y);
                const int row = y + bob + offset;
                if (row < 0 || row >= height) continue;
                uint32_t color = (pixel[0] << 16) | (pixel[1] << 8) | pixel[2];
                if (layer == 3 && y > 56 &&
                    (y + x / 3 * 5 - static_cast<int>(time * 22)) % 15 == 0)
                    color = 0xd8ffff;
                canvas[row * width + x] = color;
            }
        }
    }

    // Seven rows per glyph, in title order. No dependency on UI font setup.
    constexpr uint8_t title[][7] = {
        {17,27,21,21,17,17,17}, {4,0,12,4,4,4,14}, {0,0,30,17,17,17,17},
        {0,0,14,17,31,16,15}, {0,0,15,16,16,16,15}, {0,0,23,24,16,16,16},
        {0,0,14,1,15,17,15}, {6,8,30,8,8,8,8}, {0,8,30,8,8,8,6},
        {15,16,16,16,16,16,15}
    };
    const float reveal = startup::progress(time, 3);
    for (int i = 0; i < 10 && i < reveal * 10; ++i) {
        for (int y = 0; y < 7; ++y) {
            for (int x = 0; x < 5; ++x) {
                if (!(title[i][y] & (16 >> x))) continue;
                const int pos = (97 + y) * width + 18 + i * 6 + x;
                canvas[pos + width] = 0x345677;
                canvas[pos] = i == 9 ? 0x72e9ff : 0xf5fbff;
            }
        }
    }
    if (reveal > .55f) {
        for (int i = 0; i < 3; ++i) {
            const bool lit = static_cast<int>(time * 5) % 3 == i;
            for (int y = 0; y < 3; ++y)
                for (int x = 0; x < 3; ++x)
                    canvas[(114 + y - int(lit)) * width + 39 + i * 7 + x] =
                        lit ? 0x79ecff : 0x43678a;
        }
    }

    const int w = static_cast<int>(extent.width), h = static_cast<int>(extent.height);
    const int scale = std::max(1, std::min(w / 120, h / 192));
    const int left = (w - width * scale) / 2, top = (h - height * scale) / 2;
    std::unordered_map<uint32_t, std::vector<VkClearRect>> palette;
    for (int y = 0; y < height; ++y) {
        const int y0 = std::max(0, top + y * scale);
        const int y1 = std::min(h, top + (y + 1) * scale);
        if (y1 <= y0) continue;
        for (int x = 0; x < width;) {
            const uint32_t color = canvas[y * width + x];
            const int x0 = std::max(0, left + x * scale);
            do { ++x; } while (x < width && canvas[y * width + x] == color);
            const int x1 = std::min(w, left + x * scale);
            if (color && x1 > x0)
                palette[color].push_back({{{x0,y0}, {uint32_t(x1-x0),uint32_t(y1-y0)}},0,1});
        }
    }
    for (const auto& [rgb, rects] : palette) {
        VkClearAttachment clear{};
        clear.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        for (int channel = 0; channel < 3; ++channel) {
            const float c = ((rgb >> (16 - 8 * channel)) & 255) / 255.f;
            clear.clearValue.color.float32[channel] = !srgb ? c :
                (c <= .04045f ? c / 12.92f : std::pow((c + .055f) / 1.055f, 2.4f));
        }
        clear.clearValue.color.float32[3] = 1;
        vkCmdClearAttachments(command, 1, &clear, static_cast<uint32_t>(rects.size()), rects.data());
    }
}

} // namespace vkp
