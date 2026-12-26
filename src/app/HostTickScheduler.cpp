#include "app/HostTickScheduler.h"

#include "Config.h"

#include <algorithm>
#include <limits>
#include <ostream>

void HostTickScheduler::setPaused(bool paused) {
    m_paused = paused;
    m_stepRequested = false;
}

void HostTickScheduler::requestStep() {
    if (m_paused && !m_running) m_stepRequested = true;
}

bool HostTickScheduler::beginFrame(uint64_t elapsedNs) {
    m_starts = 0;
    if (m_paused) {
        if (m_stepRequested) m_debtNs = std::max(m_debtNs, Config::GAME_TICK_NS);
        return m_running || m_stepRequested;
    }
    const auto remaining = static_cast<uint64_t>(std::numeric_limits<int64_t>::max() - m_debtNs);
    m_debtNs += static_cast<int64_t>(std::min(remaining, elapsedNs));
    return true;
}

bool HostTickScheduler::canStart() const {
    return !m_running && (!m_paused || m_stepRequested) &&
           m_debtNs >= Config::GAME_TICK_NS && m_starts < Config::MAX_TICK_STARTS;
}

void HostTickScheduler::startTick() {
    ++m_starts;
    m_stepRequested = false;
    m_running = true;
}

void HostTickScheduler::recordSlice(Clock::duration work, bool complete) {
    m_workMs += std::chrono::duration<double, std::milli>(work).count();
    if (!complete) ++m_continuations;
}

void HostTickScheduler::commit(Clock::time_point end) {
    m_running = false;
    m_debtNs -= Config::GAME_TICK_NS;
    m_history[m_samples++ % historySize] = {end, m_workMs};
    m_workMs = 0;
}

double HostTickScheduler::elapsedTicks() const {
    return static_cast<double>(m_debtNs) / Config::GAME_TICK_NS;
}

HostTickScheduler::Stats HostTickScheduler::stats() const {
    Stats result;
    result.debt = m_debtNs / Config::GAME_TICK_NS;
    result.continuations = m_continuations;
    const auto count = std::min(m_samples, historySize);
    if (!count) return result;
    std::array<double, historySize> times{};
    for (size_t i = 0; i < count; ++i) {
        times[i] = m_history[i].milliseconds;
        result.mspt += times[i];
    }
    result.mspt /= count;
    std::sort(times.begin(), times.begin() + count);
    // Nearest rank keeps the slowest tick in P99 for small sample sets.
    result.p95 = times[(count * 95 - 1) / 100];
    result.p99 = times[(count * 99 - 1) / 100];
    const auto span = std::min<size_t>(count, 101);
    const auto latest = m_history[(m_samples - 1) % historySize].end;
    const auto oldest = m_history[(m_samples - span) % historySize].end;
    const double seconds = std::chrono::duration<double>(latest - oldest).count();
    // Catch-up repays debt. Preserve raw intervals only in the CSV.
    if (seconds > 0)
        result.tps = std::min(1e9 / Config::GAME_TICK_NS, double(span - 1) / seconds);
    return result;
}

void HostTickScheduler::writeTimingCsv(std::ostream& out) const {
    out << "commit,mspt,interval_ms\n";
    const size_t first = m_samples - std::min(historySize, m_samples);
    for (size_t i = first; i < m_samples; ++i) {
        const auto& sample = m_history[i % historySize];
        out << i + 1 << ',' << sample.milliseconds << ',';
        if (i > first)
            out << std::chrono::duration<double, std::milli>(
                sample.end - m_history[(i - 1) % historySize].end).count();
        out << '\n';
    }
}
