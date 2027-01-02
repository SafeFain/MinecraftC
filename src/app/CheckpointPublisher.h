#pragma once

#include <atomic>
#include <functional>
#include <future>

// Owns only the detached writer. Capture and store lifetime belong to the session.
class CheckpointPublisher {
public:
    using Step = std::function<bool()>;

    ~CheckpointPublisher() { discard(); }
    bool pending() const { return job.valid() || static_cast<bool>(writer); }
    bool due(float upcoming = 0) const;
    bool elapse(float seconds, bool canCapture);
    void start(Step step, bool background = false);
    void advance();
    void finish();
    void reset();
    void discard();

private:
    static constexpr float interval = 30.0f;
    float elapsed = 0;
    Step writer;
    bool background = false;
    std::atomic<bool> cancelled{false};
    // Destroy first so the async job has joined before its inputs disappear.
    std::future<void> job;
};
