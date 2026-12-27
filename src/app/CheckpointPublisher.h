#pragma once

#include <functional>

// Owns only the detached writer. Capture and store lifetime belong to the session.
class CheckpointPublisher {
public:
    using Step = std::function<bool()>;

    bool pending() const { return static_cast<bool>(writer); }
    bool due(float upcoming = 0) const;
    bool elapse(float seconds, bool canCapture);
    void start(Step step);
    void advance();
    void finish();
    void reset();

private:
    static constexpr float interval = 30.0f;
    float elapsed = 0;
    Step writer;
};
