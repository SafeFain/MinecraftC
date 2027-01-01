#include "app/CommandExecutor.h"
#include "world/WorldRuntime.h"

#include "app/DimensionSimulation.h"
#include "app/GuestRegistry.h"
#include "debug/Log.h"
#include "game/Command.h"
#include "game/EnchantingRules.h"
#include "game/Item.h"
#include "game/Localization.h"
#include "game/WorldMetadata.h"
#include "plugins/ContentQueries.h"

#include <cmath>
#include <exception>
#include <utility>

namespace {
constexpr const char* commandLogName(CommandType type) {
    switch (type) {
        case CommandType::Help: return "/help";
        case CommandType::Gamemode: return "/gamemode";
        case CommandType::Teleport: return "/tp";
        case CommandType::Time: return "/time";
        case CommandType::GameRule: return "/gamerule";
        case CommandType::Weather: return "/weather";
        case CommandType::LocateBiome: return "/locate biome";
        case CommandType::LocateStructure: return "/locate structure";
        case CommandType::Give: return "/give";
        case CommandType::Dimension: return "/dimension";
        case CommandType::Experience: return "/experience";
        case CommandType::Enchant: return "/enchant";
    }
    return "unknown";
}

std::vector<std::pair<std::string, Player*>> commandTargets(
    const CommandExecutor::Context& context, const std::string& selector) {
    std::vector<std::pair<std::string, Player*>> targets;
    const auto hostName = context.nickname.empty() ? "Player" : context.nickname;
    if (selector == "@s" || selector == "@a" || selector == hostName) targets.emplace_back(hostName, &context.player);
    context.guests.appendTargets(selector, targets);
    return targets;
}

bool enchantHeldItem(Player& actor, EnchantmentId enchantment, uint8_t level) {
    auto& stack = actor.inventory().slot(static_cast<size_t>(actor.selectedSlot()));
    if (stack.empty() || stack.id == ItemId::BOOK || stack.id == ItemId::ENCHANTED_BOOK ||
        !EnchantingRules::supports(stack.id, enchantment)) return false;
    for (size_t i = 0; i < ENCHANTMENTS.size(); ++i) {
        const auto other = static_cast<EnchantmentId>(i);
        if (other != enchantment && stack.enchantment(other) &&
            !compatibleEnchantments(enchantment, other)) return false;
    }
    return stack.components.enchantments.set(enchantment, level);
}

CommandExecutor::Result experienceCommand(const CommandExecutor::Context& context,
                                           const ParsedCommand& command, const Localization& localization) {
    using Op = ParsedCommand::ExperienceOperation;
    const auto op = command.experienceOperation;
    const auto amount = command.experienceAmount;
    const auto levels = command.experienceLevels;
    const auto& selector = command.experienceTarget;
    const auto targets = commandTargets(context, selector);
    CommandExecutor::Result result;
    if (targets.empty() || (targets.size() > 1 && (selector != "@a" || op == Op::Query))) {
        result.messages.push_back(localization.text("message.experience_target"));
        return result;
    }
    if (op == Op::Set && !levels) {
        // Each player's limit depends on their level. Validate the whole batch first.
        for (const auto& target : targets) {
            auto trial = target.second->experience();
            if (!trial.setPoints(amount)) {
                result.messages.push_back(localization.text("message.experience_points"));
                return result;
            }
        }
    }
    for (const auto& [name, actor] : targets) {
        auto& xp = actor->experience();
        if (op == Op::Query) {
            result.messages.push_back(localization.format("message.experience_query", {
                name, std::to_string(levels ? xp.level() : xp.points()),
                localization.text(levels ? "experience.levels" : "experience.points")}));
            continue;
        }
        if (op == Op::Add) {
            if (levels) xp.addLevels(amount);
            else xp.addPoints(amount);
        } else {
            if (levels) xp.setLevel(amount);
            else (void)xp.setPoints(amount);
        }
        result.messages.push_back(localization.format("message.experience_changed", {
            name, std::to_string(xp.level()), std::to_string(xp.points())}));
    }
    return result;
}
}

CommandExecutor::Result CommandExecutor::execute(
    const Context& context, const ParsedCommand& command, const Localization& localization) {
    const auto& metadata = context.metadata;
    const bool feedbackEnabled = metadata.gameRules.boolean(GameRuleId::SendCommandFeedback);
    Result result = apply(context, command, localization);
    const bool query = (command.type == CommandType::GameRule && !command.gameRuleValue) ||
        (command.type==CommandType::Experience && command.experienceOperation==ParsedCommand::ExperienceOperation::Query);
    const bool feedbackToggle = command.type == CommandType::GameRule &&
        command.gameRule.id == GameRuleId::SendCommandFeedback;
    const bool supportWarning = command.type == CommandType::GameRule &&
        gameRuleDefinition(command.gameRule.id).support != GameRuleSupport::Implemented;
    if (metadata.cheatsEnabled && command.type != CommandType::Help && !query &&
        metadata.gameRules.boolean(GameRuleId::LogAdminCommands))
        LOG_INFO("Executed local command " << commandLogName(command.type));
    if (metadata.cheatsEnabled && !feedbackEnabled && !query &&
        command.type != CommandType::Help && !feedbackToggle) {
        if (supportWarning && result.messages.size() > 1) result.messages.erase(result.messages.begin());
        else result.messages.clear();
    }
    return result;
}

CommandExecutor::Result CommandExecutor::apply(
    const Context& context, const ParsedCommand& command, const Localization& localization) {
    const auto& metadata = context.metadata;
    auto& player = context.player;
    auto& world = context.runtime.world;
    Result result;
    if (context.replica) {
        result.messages.push_back(localization.text("lan.host_commands"));
        return result;
    }
    auto message = [&](std::string value) {
        result.messages.push_back(std::move(value));
    };
    if (command.type == CommandType::Help && command.gameRuleHelp) {
        for (const auto& rule : GAME_RULES) {
            if (command.gameRuleHelpSingle && rule.id != command.gameRule.id) continue;
            message(localization.format("message.gamerule_help", {
                std::string(rule.name), gameRuleValueText({rule.type, rule.defaultValue}),
                gameRuleRange({rule.id}), std::string(rule.legacyName)}));
            const std::string support = localization.text(rule.support == GameRuleSupport::Unavailable
                ? "message.gamerule_unavailable" : rule.support == GameRuleSupport::Partial
                ? "message.gamerule_partial" : "message.gamerule_implemented");
            if (command.gameRuleHelpSingle) {
                message(localization.text("gamerule.description." + std::string(rule.name)));
                message(support);
            } else result.messages.back() += " — " + support;
        }
        return result;
    }
    if (command.type == CommandType::Help) {
        message(localization.text("message.help_header"));
        message("/help");
        message("/gamemode 0|1|3");
        message("/give <item> [1..64]");
        message("/enchant <targets> <enchantment> [level]");
        message("/experience|xp add|set <targets> <amount> [points|levels]");
        message("/experience|xp query <player> points|levels");
        message("/tp <x> <y> <z>");
        message("/time set day|night");
        message("/gamerule <rule> [<value>]");
        message("/help gamerule [<rule>]");
        message("/weather clear|rain|thunder");
        message("/dimension list|<dimension>");
        message("/locate biome <biome>");
        message(localization.text("message.help_biomes"));
        message("/locate structure <structure>");
        message(localization.text("message.help_structures"));
        return result;
    }
    if (!metadata.cheatsEnabled) {
        message(localization.text("message.cheats_disabled"));
        return result;
    }
    if (command.type == CommandType::Enchant) {
        unsigned applied = 0;
        for (const auto& target : commandTargets(context, command.experienceTarget))
            if (enchantHeldItem(*target.second, command.enchantment, command.itemCount)) ++applied;
        message(localization.text(applied ? "message.enchant_success" : "message.enchant_failed"));
        return result;
    }
    if (command.type == CommandType::Experience)
        return experienceCommand(context, command, localization);
    if (command.type == CommandType::Dimension) {
        if (command.dimensionKey == "list") {
            for (const auto& entry : Plugins::content().extensions.dimensions)
                message(entry.second.key + " · " + entry.second.name);
            return result;
        }
        try {
            const auto target = static_cast<DimensionId>(Plugins::resolveDimension(command.dimensionKey));
            result.teleported = context.travel(target);
        } catch (const std::exception&) {
            result.teleported = false;
        }
        if (result.teleported)
            message(localization.format("message.dimension_entered", {command.dimensionKey}));
        else message(localization.text("message.dimension_travel_failed"));
        return result;
    }
    if (command.type == CommandType::Give) {
        if (!isValidItemId(command.item) || command.item == ItemId::EMPTY ||
            command.itemCount < 1 || command.itemCount > 64) return result;
        const uint32_t remaining = player.inventory().add({command.item, command.itemCount, 0});
        message(localization.format("message.given", {
            localization.itemName(command.item),
            std::to_string(command.itemCount - remaining)}));
        return result;
    }
    if (command.type == CommandType::Gamemode) {
        player.configureRules(command.gameMode, metadata.difficulty);
        context.setMode(command.gameMode);
        result.gameModeChanged = command.gameMode;
        const std::string name = localization.text(
            command.gameMode == GameMode::Survival ? "common.survival" :
            command.gameMode == GameMode::Creative ? "common.creative" :
                                                     "common.spectator");
        message(localization.format("message.mode_changed", {name}));
        return result;
    }
    if (command.type == CommandType::Teleport) {
        const auto& target = command.teleport;
        context.teleport({target.x, target.y, target.z});
        result.teleported = true;
        message(localization.format("message.teleported", {
            std::to_string(target.x), std::to_string(target.y),
            std::to_string(target.z)}));
        return result;
    }
    if (command.type == CommandType::GameRule) {
        const auto ref = command.gameRule;
        const auto& rule = gameRuleDefinition(ref.id);
        if (command.gameRuleValue) {
            if (!validGameRuleValue(ref.id, *command.gameRuleValue)) {
                message(localization.text("message.gamerule_invalid"));
                return result;
            }
            context.setRule(ref.id, *command.gameRuleValue);
        }
        const auto value = ref.id == GameRuleId::DayNightDuration
            ? GameRuleValue::integer(metadata.dayNightDurationSeconds)
            : metadata.gameRules.get(ref.id);
        message(localization.format(command.gameRuleValue ? "message.gamerule_set" : "message.gamerule_query", {
            std::string(ref.adapter == GameRuleAdapter::FireEnabled ? "doFireTick" :
                ref.adapter == GameRuleAdapter::FireAway ? "allowFireTicksAwayFromPlayer" :
                ref.adapter == GameRuleAdapter::Inverted ? rule.legacyName : rule.name),
            gameRuleValueText(gameRuleQueryValue(ref, value))}));
        if (ref.id==GameRuleId::RandomTickSpeed)
            message(localization.format("message.random_tick_effective",{
                std::to_string(value.number),
                std::to_string(std::min<int64_t>(value.number,Config::RANDOM_TICK_SPEED_LIMIT))}));
        if (rule.support != GameRuleSupport::Implemented)
            message(localization.text(rule.support == GameRuleSupport::Partial
                ? "message.gamerule_partial" : "message.gamerule_unavailable"));
        return result;
    }
    if (command.type == CommandType::Time) {
        if (command.time == TimePreset::Day) {
            context.runtime.daylight.setDay();
            message(localization.text("message.time_day"));
        } else {
            context.runtime.daylight.setNight();
            message(localization.text("message.time_night"));
        }
        return result;
    }
    if (command.type == CommandType::Weather) {
        const auto policy = Plugins::dimensionContent(world.dimension()).weather;
        if (policy != MC_WEATHER_NORMAL && command.weather != static_cast<WeatherType>(policy - 1)) {
            message(localization.text("message.dimension_weather_fixed"));
            return result;
        }
        context.runtime.weather.setWeather(command.weather);
        message(localization.text(
            command.weather == WeatherType::Clear ? "message.weather_clear" :
            command.weather == WeatherType::Rain ? "message.weather_rain" :
                                                   "message.weather_thunder"));
        return result;
    }
    if (command.type == CommandType::LocateBiome) {
        const glm::dvec3 position = player.getPosition();
        const auto location = world.locateBiome(
            command.biome, static_cast<int>(std::floor(position.x)),
            static_cast<int>(std::floor(position.z)));
        if (!location) {
            message(localization.text("message.locate_not_found"));
            return result;
        }
        const double dx = static_cast<double>(location->x) - position.x;
        const double dz = static_cast<double>(location->y) - position.z;
        message(localization.format("message.locate_found", {
            localization.text("biome." +
                std::string(biomeCommandName(command.biome))),
            std::to_string(location->x), std::to_string(location->y),
            std::to_string(static_cast<int>(
                std::round(std::sqrt(dx * dx + dz * dz))))}));
        return result;
    }
    if (command.type == CommandType::LocateStructure) {
        const glm::dvec3 position = player.getPosition();
        const int x = static_cast<int>(std::floor(position.x));
        const int z = static_cast<int>(std::floor(position.z));
        if (!command.pluginStructure.empty()) {
            const auto found = world.generator().locatePluginStructure(command.pluginStructure, x, z);
            if (!found) {
                message(localization.text("message.locate_structure_not_found"));
                return result;
            }
            const double distance = glm::distance(glm::dvec2(position.x, position.z),
                                                  glm::dvec2(found->anchor[0], found->anchor[2]));
            message(localization.format("message.locate_found", {
                command.pluginStructure, std::to_string(found->anchor[0]),
                std::to_string(found->anchor[2]), std::to_string(static_cast<int>(distance))}));
            return result;
        }
        const auto location = world.locateStructure(command.structure, x, z);
        if (!location) {
            message(localization.text("message.locate_structure_not_found"));
            return result;
        }
        const double dx = static_cast<double>(location->x) - position.x;
        const double dz = static_cast<double>(location->z) - position.z;
        message(localization.format("message.locate_found", {
            std::string(structureCommandName(command.structure)),
            std::to_string(location->x), std::to_string(location->z),
            std::to_string(static_cast<int>(
                std::floor(std::sqrt(dx * dx + dz * dz))))}));
    }
    return result;
}
