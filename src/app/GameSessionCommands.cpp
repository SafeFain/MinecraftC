#include "app/GameSession.h"

#include "debug/Log.h"
#include "game/Command.h"
#include "game/EnchantingRules.h"
#include "game/Item.h"
#include "game/Localization.h"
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
}

GameSession::CommandResult GameSession::executeCommand(
    const ParsedCommand& command, const Localization& localization,
    RuntimeClock::Tick now) {
    // Synchronous callers expect a result before changing the active UI.
    // Fence a suspended tick before reading or mutating its authority state.
    finishPendingTick();
    const bool feedbackEnabled = worldMetadata.gameRules.boolean(GameRuleId::SendCommandFeedback);
    CommandResult result = executeCommandImpl(command, localization, now);
    const bool query = (command.type == CommandType::GameRule && !command.gameRuleValue) ||
        (command.type==CommandType::Experience && command.experienceOperation==ParsedCommand::ExperienceOperation::Query);
    const bool feedbackToggle = command.type == CommandType::GameRule &&
        command.gameRule.id == GameRuleId::SendCommandFeedback;
    const bool supportWarning = command.type == CommandType::GameRule &&
        gameRuleDefinition(command.gameRule.id).support != GameRuleSupport::Implemented;
    if (worldMetadata.cheatsEnabled && command.type != CommandType::Help && !query &&
        worldMetadata.gameRules.boolean(GameRuleId::LogAdminCommands))
        LOG_INFO("Executed local command " << commandLogName(command.type));
    if (worldMetadata.cheatsEnabled && !feedbackEnabled && !query &&
        command.type != CommandType::Help && !feedbackToggle) {
        if (supportWarning && result.messages.size() > 1) result.messages.erase(result.messages.begin());
        else result.messages.clear();
    }
    return result;
}

GameSession::CommandResult GameSession::executeCommandImpl(
    const ParsedCommand& command, const Localization& localization,
    RuntimeClock::Tick now) {
    CommandResult result;
    if (lanJoining) { result.messages.push_back(localization.text("lan.host_commands")); return result; }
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
    if (!worldMetadata.cheatsEnabled) {
        message(localization.text("message.cheats_disabled"));
        return result;
    }
    if (command.type == CommandType::Enchant) {
        std::vector<Player*> targets;
        const auto& target = command.experienceTarget;
        const auto hostName = hostIdentity.nickname.empty() ? "Player" : hostIdentity.nickname;
        if (target == "@s" || target == "@a" || target == hostName) targets.push_back(&player);
        if (target != "@s") for (auto& entry : guests) if (target == "@a" || target == entry.second->profile.identity.nickname) targets.push_back(&entry.second->player);
        unsigned applied = 0;
        for (auto* actor : targets) {
            auto& stack = actor->inventory().slot(static_cast<size_t>(actor->selectedSlot()));
            if (stack.empty() || stack.id == ItemId::BOOK || stack.id == ItemId::ENCHANTED_BOOK || !EnchantingRules::supports(stack.id,command.enchantment)) continue;
            bool compatible = true;
            for (size_t i = 0; i < ENCHANTMENTS.size(); ++i) if (i != static_cast<size_t>(command.enchantment) && stack.enchantment(static_cast<EnchantmentId>(i)) && !compatibleEnchantments(command.enchantment,static_cast<EnchantmentId>(i))) compatible = false;
            if (compatible && stack.components.enchantments.set(command.enchantment,command.itemCount)) ++applied;
        }
        message(localization.text(applied ? "message.enchant_success" : "message.enchant_failed"));
        return result;
    }
    if(command.type==CommandType::Experience) {
        using Op=ParsedCommand::ExperienceOperation;
        std::vector<std::pair<std::string,Player*>> targets;
        const std::string hostName=hostIdentity.nickname.empty()?"Player":hostIdentity.nickname;
        const auto& name=command.experienceTarget;
        if(name=="@s"||name=="@a"||name==hostName)targets.emplace_back(hostName,&player);
        if(name!="@s")for(auto& entry:guests)if(name=="@a"||name==entry.second->profile.identity.nickname)targets.emplace_back(entry.second->profile.identity.nickname,&entry.second->player);
        if(targets.empty()||(name!="@a"&&targets.size()>1)||(command.experienceOperation==Op::Query&&targets.size()!=1)){message(localization.text("message.experience_target"));return result;}
        if(command.experienceOperation==Op::Set&&!command.experienceLevels) {
            for(const auto& target:targets){auto trial=target.second->experience();if(!trial.setPoints(command.experienceAmount)){message(localization.text("message.experience_points"));return result;}}
        }
        for(auto& target:targets){auto& xp=target.second->experience();
            if(command.experienceOperation==Op::Add){if(command.experienceLevels)xp.addLevels(command.experienceAmount);else xp.addPoints(command.experienceAmount);}
            else if(command.experienceOperation==Op::Set){if(command.experienceLevels)xp.setLevel(command.experienceAmount);else (void)xp.setPoints(command.experienceAmount);}
            if(command.experienceOperation==Op::Query)message(localization.format("message.experience_query",{target.first,std::to_string(command.experienceLevels?xp.level():xp.points()),localization.text(command.experienceLevels?"experience.levels":"experience.points")}));
            else message(localization.format("message.experience_changed",{target.first,std::to_string(xp.level()),std::to_string(xp.points())}));
        }
        return result;
    }
    if(command.type==CommandType::Dimension) {
        if(command.dimensionKey=="list"){for(const auto& entry:Plugins::content().extensions.dimensions)message(entry.second.key+" · "+entry.second.name);return result;}
        try{const auto target=static_cast<DimensionId>(Plugins::resolveDimension(command.dimensionKey));
            if(switchDimension(target,now)){result.teleported=true;message(localization.format("message.dimension_entered",{command.dimensionKey}));}
            else message(localization.text("message.dimension_travel_failed"));
        }catch(const std::exception&){message(localization.text("message.dimension_travel_failed"));}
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
        player.configureRules(command.gameMode, worldMetadata.difficulty);
        worldMetadata.gameMode = command.gameMode;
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
        player.teleport({target.x, target.y, target.z});
        presentation.hasPose = false;
        if (!world().isGeneratedAt(static_cast<int>(std::floor(target.x)),static_cast<int>(std::floor(target.z)))) {
            // The local actor enters the same loading gate as the UI. Other
            // LAN actors can continue in their already active chunks.
            terrainGenerated=false;
            loadingGenerationComplete=false;
            loadingNewWorld=false;
        }
        world().update(player.getPosition());
        world().enqueueGeneration();
        worldLoadingStarted = now;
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
            if (ref.id == GameRuleId::DayNightDuration)
                worldMetadata.dayNightDurationSeconds = static_cast<uint32_t>(command.gameRuleValue->number);
            else {
                worldMetadata.gameRules.set(ref.id, *command.gameRuleValue);
                for (auto& runtime : simulations)
                    if (runtime) runtime->world.setGameRules(worldMetadata.gameRules);
            }
        }
        const auto value = ref.id == GameRuleId::DayNightDuration
            ? GameRuleValue::integer(worldMetadata.dayNightDurationSeconds)
            : worldMetadata.gameRules.get(ref.id);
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
            dayNightCycle().setDay();
            message(localization.text("message.time_day"));
        } else {
            dayNightCycle().setNight();
            message(localization.text("message.time_night"));
        }
        return result;
    }
    if (command.type == CommandType::Weather) {
        if (Plugins::dimensionContent(dimension).weather!=MC_WEATHER_NORMAL && command.weather!=static_cast<WeatherType>(Plugins::dimensionContent(dimension).weather-1)) {
            message(localization.text("message.dimension_weather_fixed"));
            return result;
        }
        weather().setWeather(command.weather);
        message(localization.text(
            command.weather == WeatherType::Clear ? "message.weather_clear" :
            command.weather == WeatherType::Rain ? "message.weather_rain" :
                                                   "message.weather_thunder"));
        return result;
    }
    if (command.type == CommandType::LocateBiome) {
        const glm::dvec3 position = player.getPosition();
        const auto location = world().locateBiome(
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
        if(!command.pluginStructure.empty()){const auto found=world().generator().locatePluginStructure(command.pluginStructure,static_cast<int>(std::floor(position.x)),static_cast<int>(std::floor(position.z)));if(!found){message(localization.text("message.locate_structure_not_found"));return result;}message(localization.format("message.locate_found",{command.pluginStructure,std::to_string(found->anchor[0]),std::to_string(found->anchor[2]),std::to_string(int(glm::distance(glm::dvec2(position.x,position.z),glm::dvec2(found->anchor[0],found->anchor[2]))))}));return result;}
        const auto location = world().locateStructure(
            command.structure, static_cast<int>(std::floor(position.x)),
            static_cast<int>(std::floor(position.z)));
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
