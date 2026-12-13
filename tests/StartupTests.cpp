#include "renderer/backend/vulkan/VulkanStartup.h"

#include <iostream>

int main() {
    static_assert(vkp::presented(VK_SUCCESS));
    static_assert(vkp::presented(VK_SUBOPTIMAL_KHR));
    static_assert(!vkp::presented(VK_ERROR_OUT_OF_DATE_KHR));
    static_assert(!vkp::presented(VK_ERROR_SURFACE_LOST_KHR));
    static_assert(!vkp::presented(VK_ERROR_DEVICE_LOST));
    constexpr double times[] = {0.0, 0.2, 0.4, 0.6, 0.8};
    for (int layer = 0; layer < 4; ++layer) {
        const double start = times[layer];
        const float initial = startup::progress(start, layer);
        const float middle = startup::progress(start + .1, layer);
        const float final = startup::progress(times[layer + 1], layer);
        if (initial != 0 || std::abs(middle - .5f) > 1e-6f || final != 1) {
            std::cerr << "Layer " << layer << " progress at start, midpoint and end: "
                      << initial << ", " << middle << ", " << final << '\n';
            return 1;
        }
        for (int x = 0; x < 96; ++x)
            if (startup::displacement(.8, layer, x, 44) != 0) return 2;
    }
    for (int fps : {30, 60, 144}) {
        startup::Timeline timeline;
        for (int i = 0; i <= fps; ++i) {
            const double now = double(i) / fps;
            timeline.presented(now, timeline.sample(now));
            if (timeline.finished && now < .8) return 3;
            if (!timeline.finished && now > .8) return 4;
        }
    }
    startup::Timeline timeline;
    timeline.presented(0, 0);
    if (timeline.sample(10) > .05) return 5;
    timeline.pause();
    if (timeline.sample(20) != 0) return 6;
    if (startup::hover(.8) || !startup::hover(1.3)) return 7;
    std::cout << "Startup animation checks passed\n";
}
