#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iosfwd>

class HostTickScheduler {
public:
    using Clock = std::chrono::steady_clock;
    struct Stats {
        double tps = 0, mspt = 0, p95 = 0, p99 = 0;
        int64_t debt = 0;
        uint64_t continuations = 0;
    };

    void setPaused(bool paused);
    void requestStep();
    bool paused() const { return m_paused; }
    bool running() const { return m_running; }

    // A paused frame can finish a suspended tick or run one requested step.
    bool beginFrame(uint64_t elapsedNs);
    bool canStart() const;
    void startTick();
    void recordSlice(Clock::duration work, bool complete);
    void commit(Clock::time_point end);

    double elapsedTicks() const;
    Stats stats() const;
    void writeTimingCsv(std::ostream& out) const;

private:
    bool m_paused = false;
    bool m_stepRequested = false;
    bool m_running = false;
    unsigned m_starts = 0;
    int64_t m_debtNs = 0;

    struct Sample {
        Clock::time_point end;
        double milliseconds = 0;
    };
    static constexpr size_t historySize = 600;
    std::array<Sample, historySize> m_history{};
    size_t m_samples = 0;
    double m_workMs = 0;
    uint64_t m_continuations = 0;
};
