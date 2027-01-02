#include "app/CheckpointPublisher.h"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <utility>

bool CheckpointPublisher::due(float upcoming) const {
    return !pending() && elapsed + upcoming >= interval;
}

bool CheckpointPublisher::elapse(float seconds, bool canCapture) {
    elapsed = std::min(interval, elapsed + seconds);
    if (!canCapture || !due()) return false;
    elapsed = 0;
    return true;
}

void CheckpointPublisher::start(Step step, bool runInBackground) {
    if (pending() || !step) throw std::logic_error("Invalid checkpoint publication");
    writer = std::move(step);
    background = runInBackground;
}

void CheckpointPublisher::advance() {
    // Keep the same writer and its partition cursor when publication throws.
    if (job.valid()) {
        if (job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) finish();
    } else if (background) {
        background = false;
        job = std::async(std::launch::async, [this] {
            while (!cancelled && !writer()) {}
        });
    } else if (writer && writer()) {
        writer = {};
    }
}

void CheckpointPublisher::finish() {
    background = false;
    if (job.valid()) {
        job.get();
        writer = {};
    }
    while (pending()) advance();
}

void CheckpointPublisher::reset() {
    finish();
    elapsed = 0;
}

void CheckpointPublisher::discard() {
    // A plugin fault or a transfer journal prevents any further staging.
    cancelled = true;
    if (job.valid()) job.wait();
    job = {};
    writer = {};
    cancelled = false;
    background = false;
    elapsed = 0;
}
