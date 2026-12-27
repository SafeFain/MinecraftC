#include "app/CheckpointPublisher.h"

#include <algorithm>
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

void CheckpointPublisher::start(Step step) {
    if (pending() || !step) throw std::logic_error("Invalid checkpoint publication");
    writer = std::move(step);
}

void CheckpointPublisher::advance() {
    // Keep the same writer and its partition cursor when publication throws.
    if (writer && writer()) writer = {};
}

void CheckpointPublisher::finish() {
    while (pending()) advance();
}

void CheckpointPublisher::reset() {
    finish();
    elapsed = 0;
}
