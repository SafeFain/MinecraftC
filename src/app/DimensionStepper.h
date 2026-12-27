#pragma once

#include "Config.h"
#include "app/DimensionSimulation.h"

#include <chrono>
#include <functional>
#include <span>
#include <vector>

// Borrow the current player views for one slice only. Continuations keep the
// phase, fluid allowance and sampled positions, never pointers into the roster.
class DimensionStepper {
public:
    using Clock = std::chrono::steady_clock;
    struct Budget {
        Clock::time_point deadline;
        size_t fluids = Config::FLUID_UPDATES_PER_FRAME;
        static Budget synchronous();
        bool expired() const { return Clock::now() >= deadline; }
    };
    struct Target {
        DimensionId id;
        DimensionSimulation& runtime;
        std::vector<EntityPlayerView> players;
    };
    struct Hooks {
        std::function<void(DimensionSimulation&)> lightning;
        std::function<void(DimensionId)> publish;
    };

    bool participating(DimensionId id) const;
    bool advance(std::span<const Target> targets, Budget& budget, bool peaceful,
                 bool advanceWeather, const Hooks& hooks);

private:
    enum class Phase { Entities, Weather, BlockEntities, Interactive, Reactions, Fluid, Random, Environment, Complete };
    struct Progress {
        Phase phase = Phase::Entities;
        size_t fluidExamined = 0;
        std::vector<glm::dvec3> positions;
    };
    std::vector<Progress> progress;
    size_t cursor = 0;

    static bool step(const Target& target, Progress& work, Budget& budget,
                     bool peaceful, bool advanceWeather, const Hooks& hooks);
};
