#include "app/CheckpointPublisher.h"
#include "app/HostTickScheduler.h"
#include "app/LocalTickInput.h"
#include "Config.h"

#include <chrono>
#include <future>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace std::chrono_literals;
using Time = HostTickScheduler::Clock::time_point;
constexpr uint64_t tick = Config::GAME_TICK_NS;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void publication() {
    CheckpointPublisher publisher;
    require(!publisher.elapse(29, true) && publisher.due(1), "save due before catch-up");
    require(!publisher.elapse(3, false) && publisher.elapse(0, true), "lost suspended save");
    int attempts = 0;
    publisher.start([&] {
        if (++attempts == 2) throw std::runtime_error("injected publication failure");
        return attempts == 4;
    });
    publisher.advance();
    require(attempts == 1 && !publisher.elapse(31, true), "overlapping snapshots");
    bool failed = false;
    try { publisher.finish(); } catch (const std::runtime_error&) { failed = true; }
    require(failed && publisher.pending(), "failed publication lost its cursor");
    publisher.finish();
    require(attempts == 4 && !publisher.pending() && publisher.due(), "drain lost elapsed time");
    publisher.reset();
    require(!publisher.due(), "timer survived world change");
}

void backgroundPublication() {
    std::promise<void> entered, release;
    auto gate = release.get_future();
    int attempts = 0;
    CheckpointPublisher publisher;
    publisher.start([&] {
        if (++attempts == 1) {
            entered.set_value();
            if (gate.wait_for(5s) != std::future_status::ready)
                throw std::runtime_error("frame waited for blocked storage");
            return false;
        }
        if (attempts == 2) throw std::runtime_error("background write failed");
        return true;
    }, true);
    publisher.advance();
    require(entered.get_future().wait_for(5s) == std::future_status::ready,
            "background writer did not start");
    publisher.advance();
    require(publisher.pending() && !publisher.elapse(31, true), "busy writer allowed recapture");
    release.set_value();
    bool failed = false;
    try { publisher.finish(); } catch (const std::runtime_error& error) {
        failed = std::string_view(error.what()) == "background write failed";
    }
    require(failed && publisher.pending() && attempts == 2, "background failure lost its cursor");
    publisher.advance();
    require(!publisher.pending() && attempts == 3 && publisher.due(), "background retry lost elapsed time");
    publisher.start([] { return true; }, true);
    publisher.reset();
    require(!publisher.pending() && !publisher.due(), "synchronous drain left a pending job");
    publisher.start([] { return false; }, true);
    publisher.advance();
    publisher.discard();
    require(!publisher.pending() && !publisher.due(), "faulted session retained a writer");
}

void scheduling() {
    HostTickScheduler clock;
    require(clock.beginFrame(tick / 2) && !clock.canStart() && clock.elapsedTicks() == .5,
            "sub-tick time must accumulate");
    clock.beginFrame(tick / 2);
    require(clock.canStart(), "exact tick boundary");
    clock.beginFrame(0);
    require(clock.canStart(), "terrain wait must retain debt");
    clock.startTick();
    clock.recordSlice(2ms, false);
    require(clock.running() && clock.stats().debt == 1 && clock.stats().mspt == 0,
            "incomplete tick was published");
    clock.beginFrame((Config::MAX_TICK_STARTS + 1) * tick);
    require(!clock.canStart(), "resuming a tick must exclude new starts");
    clock.recordSlice(3ms, true);
    clock.commit(Time{});
    require(clock.stats().mspt == 5 && clock.stats().continuations == 1,
            "slice accounting must exclude frame gaps");
    for (unsigned i = 0; i < Config::MAX_TICK_STARTS; ++i) {
        require(clock.canStart(), "resume consumed a start");
        clock.startTick();
        clock.commit(Time{} + (i + 1) * 1ms);
    }
    require(!clock.canStart() && clock.stats().debt == 1 && clock.stats().tps == 20,
            "catch-up must cap starts and TPS while retaining debt");
    clock.beginFrame(UINT64_MAX);
    require(clock.stats().debt == INT64_MAX / Config::GAME_TICK_NS, "elapsed time overflow");
}

void singleStep() {
    HostTickScheduler clock;
    clock.setPaused(true);
    require(!clock.beginFrame(tick) && !clock.canStart(), "paused clock advanced");
    clock.requestStep();
    clock.requestStep();
    require(clock.beginFrame(tick * 10) && clock.canStart(), "step did not start");
    clock.startTick();
    clock.recordSlice(1ms, false);
    clock.requestStep();
    require(clock.beginFrame(tick) && clock.running(), "pause blocked continuation");
    clock.commit(Time{});
    require(!clock.beginFrame(tick) && !clock.canStart() && clock.stats().debt == 0,
            "single step queued multiple ticks");
    clock.setPaused(false);
    clock.beginFrame(2 * tick);
    clock.setPaused(true);
    clock.requestStep();
    clock.beginFrame(0);
    clock.startTick();
    clock.commit(Time{});
    require(!clock.canStart() && clock.stats().debt == 1, "step consumed catch-up debt");
}

void timingHistory() {
    HostTickScheduler clock;
    for (int i = 0; i <= 600; ++i) {
        clock.beginFrame(tick);
        clock.startTick();
        clock.recordSlice(i * 1ms, true);
        clock.commit(Time{} + i * 100ms);
    }
    const auto stats = clock.stats();
    require(stats.mspt == 300.5 && stats.p95 == 570 && stats.p99 == 594 && stats.tps == 10,
            "timing statistics after wrap");
    std::ostringstream csv;
    clock.writeTimingCsv(csv);
    require(csv.str().starts_with("commit,mspt,interval_ms\n2,1,\n3,2,100\n") &&
            csv.str().ends_with("601,600,100\n"), "timing export order after wrap");
}

void inputBuffer() {
    LocalTickInput input;
    using Kind = LocalTickInput::Action::Kind;
    input.queueLook({1, 2});
    input.queueLook({3, 4});
    input.queueButton(false, ButtonAction::Press);
    input.queueLook({5, 6});
    input.queueSlot(7);
    input.queueButton(true, ButtonAction::Release);
    input.queueLook({std::numeric_limits<float>::infinity(), 0});
    require(input.cameraAngles({0, 0}) == glm::vec2(5, 6), "invalid look replaced preview");
    auto batch = input.takeActions();
    require(input.cameraAngles({0, 0}) == glm::vec2(0), "stale preview after dispatch");
    input.queueSlot(8);
    require(batch.size() == 5 && batch[0].kind == Kind::Look && batch[0].angles.x == 3 &&
            batch[1].kind == Kind::Attack && batch[2].angles.x == 5 &&
            batch[3].kind == Kind::Slot && batch[3].slot == 7 &&
            batch[4].kind == Kind::Use && batch[4].action == ButtonAction::Release,
            "look coalescing crossed an action");
    auto next = input.takeActions();
    require(next.size() == 1 && next.front().slot == 8, "action batch was not isolated");

    InputState frame;
    frame.setVirtual(InputAction::Jump, 1);
    frame.update({});
    input.accumulateMovement(frame);
    frame.beginFrame();
    frame.setVirtual(InputAction::Jump, 0);
    frame.setVirtual(InputAction::MoveForward, .5f);
    frame.update({});
    input.accumulateMovement(frame);
    require(input.movement()->pressed(InputAction::Jump) && input.movement()->released(InputAction::Jump),
            "lost movement edges between ticks");
    input.finishMovement();
    require(!input.movement()->pressed(InputAction::Jump) && !input.movement()->released(InputAction::Jump)
            && input.movement()->value(InputAction::MoveForward) == .5f, "held state or edges leaked");
    input.clearMovement();
    require(!input.movement(), "control release retained movement");
}
}

int main() {
    try {
        publication();
        backgroundPublication();
        scheduling();
        singleStep();
        timingHistory();
        inputBuffer();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
