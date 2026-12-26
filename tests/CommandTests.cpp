#include "game/Command.h"
#include "GameRuleCommandTests.h"
#include "game/TextWrap.h"

#include <cstdlib>
#include <iostream>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(1);
    }
}
}

// Experience uses the Java command argument order and integer bounds.
void experienceCommandTests() {
    for(const auto& command:{"/xp add @s 7","/experience add @a -20 levels","/xp set Player 3 points","/xp query @s levels"})
        require(parseCommand(command).command.has_value(),"experience command accepted");
    for(const auto& command:{"/xp","/xp add @e 1","/xp set @s -1","/xp add @s 1.5","/xp add @s 2147483648","/xp query @s","/xp query @s points extra"})
        require(!parseCommand(command).command,"invalid experience command rejected");
    require(!commandSuggestions("/xp q",5).empty(),"experience operation completion");
}

int main(int argc, char** argv) {
    experienceCommandTests();
    require(commandSuggestions("/dim",4).size()==1 &&
            !commandSuggestions("/enchant @s ",12).empty(),"dimension and enchant completion");
    if (argc > 1) verifyGameRuleBaseline(argv[1]);
    const auto give = parseCommand("/give stone_bricks 64");
    require(give.command && give.command->type == CommandType::Give &&
            give.command->item == ItemId::STONE_BRICKS && give.command->itemCount == 64,
            "give parses the stable item name and count");
    require(parseCommand("/give bone_meal").command->itemCount == 1,
            "give count defaults to one");
    for (const char* invalid : {"/give", "/give missing", "/give stone_bricks 0",
         "/give stone_bricks 65", "/give stone_bricks -1", "/give stone_bricks 1.5",
         "/give stone_bricks 999999999999", "/give stone_bricks 2 extra"})
        require(!parseCommand(invalid).command, "give rejects invalid names/counts/arguments");
    const std::string prefix = "/give polished_";
    const auto polished=commandSuggestions(prefix,prefix.size());
    for(const char* name:{"polished_granite","polished_basalt","polished_limestone","polished_tuff","polished_blackstone"})
        require(std::any_of(polished.begin(),polished.end(),[&](const auto& suggestion){return suggestion.text==name;}),
            "give completion omitted a polished variant");
    for(const auto& suggestion:polished)require(suggestion.text.rfind("polished_",0)==0&&itemFromCommandName(suggestion.text).has_value(),
        "give completion returned a nonmatching or unknown item");
    for (uint16_t raw = 183; raw <= 208; ++raw) {
        const auto item = static_cast<ItemId>(raw);
        require(itemFromCommandName(itemCommandName(item)) == item,
                "new item command names round trip");
    }

    const auto englishLines = wrapTextPixels("alpha beta gamma", 10.0f,
        [](const std::string& text) { return static_cast<float>(text.size()); });
    require(englishLines.size() == 2 && englishLines[0] == "alpha beta" &&
            englishLines[1] == "gamma", "English chat did not wrap at a word boundary");
    const auto chineseLines = wrapTextPixels("沼泽丛林恶地", 6.0f,
        [](const std::string& text) {
            return static_cast<float>(utf8CodepointCount(text) * 2);
        });
    require(chineseLines.size() == 2 && chineseLines[0] == "沼泽丛" &&
            chineseLines[1] == "林恶地", "CJK chat was not wrapped on UTF-8 boundaries");

    const auto duration = parseCommand("/gamerule DayNightDuration 1200");
    require(duration.command && duration.command->type == CommandType::GameRule &&
            duration.command->gameRuleValue && duration.command->gameRuleValue->number == 1200,
            "day/night gamerule accepts seconds");
    require(parseCommand("/gamerule DayNightDuration 1").command &&
            parseCommand("/gamerule DayNightDuration 4294967295").command,
            "duration accepts full positive uint32 range");
    for (const char* input : {"/gamerule", "/gamerule daynightduration 1200",
            "/gamerule DayNightDuration 0",
            "/gamerule DayNightDuration -1", "/gamerule DayNightDuration 1.5",
            "/gamerule DayNightDuration NaN", "/gamerule DayNightDuration inf",
            "/gamerule DayNightDuration 4294967296",
            "/gamerule DayNightDuration 999999999999999999999999",
            "/gamerule DayNightDuration 1200 extra"})
        require(parseCommand(input).error.has_value(), "invalid gamerule rejected");
    const auto ruleSuggestions = commandSuggestions("/gamerule Day", 13);
    require(ruleSuggestions.size() == 1 && ruleSuggestions[0].text == "DayNightDuration",
            "gamerule name supports completion");
    const auto commandSuggestion = commandSuggestions("/gamer", 6);
    require(commandSuggestion.size() == 1 && commandSuggestion[0].text == "/gamerule",
            "gamerule command supports completion");

    const auto help = parseCommand("/help");
    require(help.command && help.command->type == CommandType::Help,
            "help command was not parsed");
    const auto locate = parseCommand("/locate biome plain");
    require(locate.command && locate.command->type == CommandType::LocateBiome &&
            locate.command->biome == Biome::PLAINS,
            "plain biome locate command was not parsed");
    const auto jungle = parseCommand("/locate biome jungle");
    require(jungle.command && jungle.command->biome == Biome::JUNGLE,
            "jungle biome locate command was not parsed");
    const auto deepOcean = parseCommand("/locate biome deep_ocean");
    require(deepOcean.command && deepOcean.command->biome == Biome::DEEP_OCEAN,
            "underscore biome locate command was not parsed");
    for (int i = 0; i < BIOME_COUNT; ++i) {
        const Biome biome = static_cast<Biome>(i);
        const auto parsed = parseCommand(
            "/locate biome " + std::string(biomeCommandName(biome)));
        require(parsed.command && parsed.command->biome == biome,
                "a registered biome name was not accepted by locate");
    }
    const auto locateError = parseCommand("/locate biome volcano");
    require(locateError.error && locateError.error->position == 14 &&
            locateError.error->expected == "a valid biome (see /help)",
            "locate error did not identify the unsupported biome argument");
    for (const StructureType type : STRUCTURE_TYPES) {
        const auto parsed = parseCommand(
            "/locate structure " + std::string(structureCommandName(type)));
        require(parsed.command &&
                    parsed.command->type == CommandType::LocateStructure &&
                    parsed.command->structure == type,
                "a registered structure name was not accepted by locate");
        const auto namespaced = parseCommand(
            "/locate structure minecraftc:" + std::string(structureCommandName(type)));
        require(namespaced.command && namespaced.command->structure == type,
                "a registered namespaced structure was not accepted by locate");
    }
    const auto namespacedStructure =
        parseCommand("/locate structure minecraftc:igloo");
    require(namespacedStructure.command &&
                namespacedStructure.command->structure == StructureType::Igloo,
            "the project-namespaced structure identifier was not accepted");
    const auto structureError =
        parseCommand("/locate structure stronghold");
    require(structureError.error && structureError.error->position == 18 &&
                structureError.error->expected ==
                    "a valid structure (see /help)",
            "locate error did not identify the unsupported structure argument");

    const auto locateKindSuggestions = commandSuggestions("/locate st", 10);
    require(locateKindSuggestions.size() == 1 &&
                locateKindSuggestions[0].text == "structure" &&
                locateKindSuggestions[0].start == 8,
            "locate subcommand completion did not suggest structure");
    const std::string structurePrefix = "/locate structure de";
    const auto structureSuggestions = commandSuggestions(
        structurePrefix, structurePrefix.size());
    for(const char* name:{"desert_temple","desert_village","desert_well"})
        require(std::any_of(structureSuggestions.begin(),structureSuggestions.end(),[&](const auto& suggestion){return suggestion.text==name;}),
            "structure argument completion omitted a desert structure");
    require(std::is_sorted(structureSuggestions.begin(),structureSuggestions.end(),[](const auto& a,const auto& b){return a.text<b.text;}),
            "structure completion must be sorted");
    for(const auto& suggestion:structureSuggestions)require(suggestion.text.rfind("de",0)==0&&parseStructureCommandName(suggestion.text).has_value(),
        "structure completion returned an invalid match");
    const std::string heavenStructurePrefix = "/locate structure cloud";
    const auto heavenStructureSuggestions = commandSuggestions(
        heavenStructurePrefix, heavenStructurePrefix.size());
    require(heavenStructureSuggestions.size() == 1 &&
                heavenStructureSuggestions[0].text == "cloudspire_tower",
            "Heaven structure argument completion is missing");
    const std::string skywayPrefix = "/locate structure sky";
    const auto skywaySuggestions = commandSuggestions(
        skywayPrefix, skywayPrefix.size());
    require(skywaySuggestions.size() == 1 &&
                skywaySuggestions[0].text == "skyway_shrine" &&
                parseStructureCommandName("minecraftc:skyway_shrine") ==
                    StructureType::SkywayShrine,
            "Skyway Shrine parsing or completion is missing");
    const std::string middleInput = "/locate structure ruined_x extra";
    const size_t middleCursor = middleInput.find("_x");
    const auto middleSuggestions = commandSuggestions(middleInput, middleCursor);
    require(middleSuggestions.size() == 1 &&
                middleSuggestions[0].text == "ruined_tower" &&
                middleSuggestions[0].end == middleInput.find(' ', 18),
            "completion in the middle of a token did not preserve its range");
    const auto timeError = parseCommand("/time noon");
    require(timeError.error && timeError.error->position == 6 &&
            timeError.error->expected == "set",
            "time syntax error did not preserve its source position");
    const auto unknown = parseCommand("/unknown");
    require(unknown.error && unknown.error->kind == CommandErrorKind::UnknownCommand &&
            unknown.error->position == 1,
            "unknown command did not preserve its source position");

    require(parseGamemodeCommand("/gamemode 0") == GameMode::Survival,
            "gamemode 0 did not select Survival");
    require(parseGamemodeCommand("/gamemode 1") == GameMode::Creative,
            "gamemode 1 did not select Creative");
    require(parseGamemodeCommand("/gamemode 3") == GameMode::Spectator,
            "gamemode 3 did not select Spectator");
    require(!parseGamemodeCommand("/gamemode 2"),
            "unsupported game mode was accepted");
    require(!parseGamemodeCommand("/gamemode 1 extra"),
            "trailing command input was accepted");
    require(!parseGamemodeCommand("/give 1"),
            "unknown command was accepted");
    require(parseTimeSetCommand("/time set day") == TimePreset::Day,
            "time set day was not parsed");
    require(parseTimeSetCommand("/time set night") == TimePreset::Night,
            "time set night was not parsed");
    require(!parseTimeSetCommand("/time day") &&
            !parseTimeSetCommand("/time set noon") &&
            !parseTimeSetCommand("/time set day extra"),
            "invalid time command was accepted");
    require(parseWeatherCommand("/weather clear") == WeatherType::Clear &&
            parseWeatherCommand("/weather rain") == WeatherType::Rain &&
            parseWeatherCommand("/weather thunder") == WeatherType::Thunder,
            "weather command was not parsed");
    require(!parseWeatherCommand("/weather snow") &&
            !parseWeatherCommand("/weather rain 600") &&
            !parseWeatherCommand("/weather"),
            "invalid weather command was accepted");
    const auto teleport = parseTeleportCommand("/tp -12.5 80 44.25");
    require(teleport && teleport->x == -12.5 && teleport->y == 80.0 &&
            teleport->z == 44.25,
            "teleport coordinates were not parsed");
    const auto border = parseTeleportCommand("/tp -3000000000 319 3000000000");
    require(border && border->x == -3000000000.0 &&
            border->z == 3000000000.0,
            "teleport horizontal limit was not accepted precisely");
    require(!parseTeleportCommand("/tp 1 2"),
            "incomplete teleport was accepted");
    require(!parseTeleportCommand("/tp 1 2 3 extra"),
            "teleport with trailing input was accepted");
    require(!parseTeleportCommand("/tp inf 2 3"),
            "non-finite teleport coordinate was accepted");
    require(!parseTeleportCommand("/tp 3000000001 2 3"),
            "out-of-range teleport coordinate was accepted");
    std::cout << "Command parsing tests passed\n";
}
