#include "renderer/backend/vulkan/VulkanHelpers.h"

#include <iostream>
#include <limits>

int main() {
    VkSurfaceCapabilitiesKHR surface{};
    surface.minImageExtent = {1, 1};
    surface.maxImageExtent = {4096, 4096};
    // SDL can still report the pre-minimize size until the next event pump.
    for (auto size : {VkExtent2D{0, 0}, VkExtent2D{0, 720}, VkExtent2D{1280, 0}}) {
        surface.currentExtent = size;
        if (vkhelp::chooseExtent(surface, 1280, 720)) {
            std::cerr << "Minimized surface accepted for rendering\n";
            return 1;
        }
    }
    surface.currentExtent = {1920, 1080};
    const auto restored = vkhelp::chooseExtent(surface, 1280, 720);
    if (!restored || restored->width != 1920 || restored->height != 1080) {
        std::cerr << "Restored fixed surface extent ignored\n";
        return 1;
    }

    constexpr auto variable = std::numeric_limits<uint32_t>::max();
    surface.currentExtent = {variable, variable};
    surface.minImageExtent = {16, 16};
    surface.maxImageExtent = {0, 0};
    if (vkhelp::chooseExtent(surface, 1280, 720)) {
        std::cerr << "Zero maximum extent accepted\n";
        return 1;
    }
    surface.maxImageExtent = {1024, 768};
    if (vkhelp::chooseExtent(surface, 0, 720) || vkhelp::chooseExtent(surface, 1280, 0)) {
        std::cerr << "Zero pixel size clamped to a drawable size\n";
        return 1;
    }
    const auto resized = vkhelp::chooseExtent(surface, 1280, 8);
    if (!resized || resized->width != 1024 || resized->height != 16) {
        std::cerr << "Variable surface size not clamped to supported range\n";
        return 1;
    }
}
