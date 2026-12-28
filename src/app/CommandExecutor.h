#pragma once

#include "game/GameRules.h"
#include "game/GameRuleRegistry.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>
#include <glm/vec3.hpp>

class GuestRegistry;
class Localization;
class Player;
struct DimensionSimulation;
struct ParsedCommand;
struct WorldMetadata;

class CommandExecutor {
public:
    struct Result {
        std::vector<std::string> messages;
        std::optional<GameMode> gameModeChanged;
        bool teleported = false;
    };

    // Borrowed for a single synchronous command. Travel can change the active
    // dimension, so a subsequent command must obtain a fresh context.
    struct Context {
        bool replica;
        const WorldMetadata& metadata;
        Player& player;
        DimensionSimulation& runtime;
        GuestRegistry& guests;
        const std::string& nickname;
        std::function<void(GameMode)> setMode;
        std::function<void(GameRuleId, GameRuleValue)> setRule;
        std::function<void(glm::dvec3)> teleport;
        std::function<bool(DimensionId)> travel;
    };

    static Result execute(const Context&, const ParsedCommand&, const Localization&);

private:
    static Result apply(const Context&, const ParsedCommand&, const Localization&);
};
