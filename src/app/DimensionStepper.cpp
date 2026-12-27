#include "app/DimensionStepper.h"

#include "debug/PerformanceStages.h"
#include "player/Player.h"
#include "plugins/ContentQueries.h"

#include <limits>

DimensionStepper::Budget DimensionStepper::Budget::synchronous() {
    return {Clock::time_point::max(), std::numeric_limits<size_t>::max()};
}

bool DimensionStepper::participating(DimensionId id) const {
    const auto index = static_cast<size_t>(id);
    return index < progress.size() && progress[index].phase != Phase::Entities;
}

bool DimensionStepper::advance(std::span<const Target> targets, Budget& budget,
                               bool peaceful, bool advanceWeather, const Hooks& hooks) {
    bool pending = false;
    bool attempted = false;
    for (size_t offset = 0; offset < targets.size(); ++offset) {
        const size_t index = (cursor + offset) % targets.size();
        const auto& target = targets[index];
        const auto slot = static_cast<size_t>(target.id);
        if (slot >= progress.size()) progress.resize(slot + 1);
        auto& work = progress[slot];
        if (work.phase == Phase::Complete) continue;
        // Allow one runnable dimension to progress even with a zero slice.
        if (attempted && budget.expired()) {
            cursor = index;
            return false;
        }
        attempted = true;
        if (!step(target, work, budget, peaceful, advanceWeather, hooks)) pending = true;
    }
    if (pending) {
        cursor = (cursor + 1) % targets.size();
        return false;
    }

    // Transaction packets use the previous clock plus one. Do not publish
    // any dimension until all participants have completed their writes.
    for (const auto& target : targets) hooks.publish(target.id);
    for (const auto& target : targets) {
        ++target.runtime.ticks;
        progress[static_cast<size_t>(target.id)].phase = Phase::Entities;
    }
    cursor = 0;
    return true;
}

bool DimensionStepper::step(const Target& target, Progress& work, Budget& budget,
                            bool peaceful, bool advanceWeather, const Hooks& hooks) {
    auto& runtime = target.runtime;
    const auto& views = target.players;
    const auto& policy = Plugins::dimensionContent(target.id);
    auto& world = runtime.world;
    if (work.phase == Phase::Entities) {
        Perf::Phase timer{Perf::Entities, {"Entities"}};
        if (policy.weather != MC_WEATHER_NORMAL)
            runtime.weather.setWeather(static_cast<WeatherType>(policy.weather - 1));
        work.positions.clear();
        for (const auto& view : views) work.positions.push_back(view.player->getPosition());
        runtime.entities.update(views, static_cast<float>(Config::GAME_TICK_NS / 1'000'000'000.0),
                                runtime.daylight.isDay(), peaceful, runtime.weather.thundering(),
                                runtime.weather.raining(), runtime.ticks);
        work.phase = Phase::Weather;
        if (budget.expired()) return false;
    }
    if (work.phase == Phase::Weather) {
        Perf::Phase timer{Perf::Weather, {"Weather"}};
        if (policy.weather == MC_WEATHER_NORMAL) runtime.weather.tick(advanceWeather);
        hooks.lightning(runtime);
        work.phase = Phase::BlockEntities;
        if (budget.expired()) return false;
    }
    if (work.phase == Phase::BlockEntities) {
        Perf::Phase timer{Perf::BlockEntities, {"BlockEntities"}};
        world.tickBlockEntities();
        work.phase = Phase::Interactive;
        if (budget.expired()) return false;
    }
    if (work.phase == Phase::Interactive) {
        Perf::Phase timer{Perf::Redstone, {"Redstone"}};
        RedstoneWorkBudget redstone;
        redstone.deadline = budget.deadline;
        if (!world.tickInteractiveBlocks([&](const glm::ivec3& p) { return runtime.entities.arrowTouchesButton(p); },
                                         redstone)) return false;
        work.phase = Phase::Reactions;
        if (budget.expired()) return false;
    }
    if (work.phase == Phase::Reactions) {
        Perf::Phase timer{Perf::Reactions, {"Reactions"}};
        for (const auto& sweep : world.takePistonSweeps()) {
            runtime.entities.pushPiston(sweep);
            for (const auto& view : views) view.player->pushPiston(sweep);
        }
        for (const auto& drop : world.takeSupportDrops())
            runtime.entities.spawnItem(glm::dvec3(drop.first) + glm::dvec3(.5), drop.second);
        work.phase = Phase::Fluid;
        if (budget.expired()) return false;
    }
    const auto tick = runtime.ticks + 1;
    if (work.phase == Phase::Fluid) {
        Perf::Phase timer{Perf::Fluids, {"Fluids"}};
        const size_t allowance = Config::FLUID_UPDATES_PER_TICK - work.fluidExamined;
        if (budget.fluids < allowance) return false;
        const auto stats = world.tickFluids(tick, FluidTickBudget{allowance, budget.deadline, true});
        work.fluidExamined += stats.examined;
        budget.fluids -= stats.examined;
        if (stats.deadlineReached) return false;
        work.fluidExamined = 0;
        work.phase = Phase::Random;
        if (budget.expired()) return false;
    }
    if (work.phase == Phase::Random) {
        Perf::Phase timer{Perf::Random, {"Random"}};
        if (!world.stepRandomTicks(work.positions, tick, runtime.weather.raining(),
                                   Config::RANDOM_TICK_DRAWS_PER_TICK)) return false;
        work.phase = Phase::Environment;
        if (budget.expired()) return false;
    }
    if (work.phase == Phase::Environment) {
        Perf::Phase timer{Perf::Environment, {"Environment"}};
        if (tick % 20 == 0) world.tickWeather(runtime.weather, runtime.daylight.isDay(), tick);
        for (const auto& position : world.takeTntIgnitions()) runtime.entities.primeTnt(position, 4, false);
        work.phase = Phase::Complete;
    }
    return true;
}
