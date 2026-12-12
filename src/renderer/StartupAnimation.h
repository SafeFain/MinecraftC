#pragma once

#include <algorithm>
#include <cmath>

namespace startup {

// Only advance across two visible frames. Cap a single advance so a blocking
// driver or plugin call cannot skip an entire assembly stage.
struct Timeline {
    double elapsed = 0;
    double last = -1;
    bool finished = false;

    void pause() { last = -1; }
    double sample(double now) const {
        return elapsed + (last < 0 ? 0 : std::clamp(now - last, 0.0, 0.05));
    }
    void presented(double now, double time) {
        elapsed = time;
        last = now;
        finished = elapsed >= 0.8;
    }
};

inline float progress(double seconds, int layer) {
    return static_cast<float>(std::clamp(seconds * 5 - layer, 0.0, 1.0));
}

inline int displacement(double seconds, int layer, int x, int y) {
    const float p = progress(seconds, layer);
    const float delay = ((x / 8 * 17 + y / 8 * 11) % 7) * 0.055f;
    const float t = std::clamp((p - delay) / (1 - delay), 0.f, 1.f);
    return t == 0 ? 128 : static_cast<int>(std::round(16 * (1 - t) * (1 - t)));
}

inline int hover(double seconds) {
    return static_cast<int>(std::round(2 * std::sin(std::max(0.0, seconds - .8) * 2.8)));
}

} // namespace startup
