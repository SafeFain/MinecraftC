#include "TestSupport.h"
#include "HeavenContentFixture.h"
#include "game/ArabicShaper.h"
#include "game/Localization.h"
#include "core/Utf8.h"
#include "world/Biome.h"
#include "plugins/ContentMutation.h"
#include "plugins/ContentQueries.h"

#include <nlohmann/json.hpp>
#include <stb_truetype.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <set>
#include <unordered_set>
#include <vector>

#ifndef MINECRAFTC_SOURCE_DIR
#error MINECRAFTC_SOURCE_DIR must be defined
#endif

namespace {
void require(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(1);
    }
}
std::multiset<std::string> placeholders(const std::string& value) {
    static const std::regex marker(R"(\{[0-9]+\})");
    std::multiset<std::string> result;
    for(std::sregex_iterator it(value.begin(),value.end(),marker),end;it!=end;++it)result.insert(it->str());
    return result;
}
}

int main() try {
    installHeavenFixture();
    const std::filesystem::path root = MINECRAFTC_SOURCE_DIR;
    Localization localization;
    localization.load(root / "assets");
    const auto readDictionary=[&](const std::filesystem::path& path) {
        std::ifstream input(path);nlohmann::json dictionary;input>>dictionary;
        require(dictionary.is_object(),"authored language dictionary parses");return dictionary;
    };
    const auto english=readDictionary(root/"assets/lang/en_us.json");
    const auto chinese=readDictionary(root/"assets/lang/zh_cn.json");
    const auto chineseOverrides=readDictionary(root/"assets/lang/overrides/zh_cn.json");
    require(localization.language()==Language::English &&
            localization.text("menu.home.singleplayer")==english.at("menu.home.singleplayer").get<std::string>(),
            "English is the initial language and resolves the authored dictionary");
    localization.setLanguage(Language::SimplifiedChinese);
    require(localization.text("menu.home.singleplayer")==chinese.at("menu.home.singleplayer").get<std::string>(),
            "changing language selects the corresponding dictionary");
    // Controlled grammar fixture protects formatting independently of shipped copy.
    auto& chinesePlugin=Plugins::mutableContentState().extensions.translations["zh_cn"];
    chinesePlugin["audit:format"]="{1}:{0}/{1} {9}";
    require(localization.format("audit:format",{"first","Second"})=="Second:first/Second {9}",
            "format replaces repeated/out-of-order arguments and retains unmatched placeholders");
    chinesePlugin.erase("audit:format");
    require(localization.text("sleep.travel_heaven")==localization.text("official_heaven:travel.heaven"),
            "historical travel key resolves the namespaced provider translation");
    for(const auto dimension:{DimensionId::Overworld,DimensionId::Heaven}) {
        const auto name=localization.dimensionName(dimension);
        require(!name.empty() && localization.format("loading.enter_dimension",{name}).find(name)!=std::string::npos,
                "dimension loading includes the localized dimension name");
    }
    require(localization.dimensionName(DimensionId::Heaven)==chineseOverrides.at("official_heaven:dimension.heaven").get<std::string>(),
            "host override takes precedence over the provider dictionary");
    for(const auto item:{ItemId::SKYROOT_PLANKS,ItemId::SUNSTONE_BRICKS}) {
        const auto& key=Plugins::content().extensions.nameKeys.at(Plugins::itemKey(item));
        require(localization.itemName(item)==chineseOverrides.at(key).get<std::string>(),"item names honor host overrides");
    }
    for (const Language language : languagesByEnglishName())
        require(localization.hasTranslation(language, "loading.lod"),
                "distant-terrain loading is translated in every language");
    for (const Language language : languagesByEnglishName())
        for (const char* key : {"settings.quality_title", "settings.quality_feature",
                "settings.quality_msaa", "settings.quality_normals", "settings.quality_cirrus",
                "settings.quality_cloud_shadows", "settings.quality_screen_ao",
                "settings.quality_actors", "settings.quality_water_depth"})
            require(localization.hasTranslation(language,key),"quality comparison labels are translated");
    require(localization.hasTranslation(Language::English, "menu.create.world_type") &&
            localization.hasTranslation(Language::SimplifiedChinese,
                                         "menu.create.world_type") &&
            localization.hasTranslation(Language::English, "common.superflat") &&
            localization.hasTranslation(Language::SimplifiedChinese,
                                         "common.superflat"),
            "world type strings are translated in both languages");
    constexpr const char* inputSettingsKeys[] = {
        "settings.key_bindings", "settings.key_bindings_title",
        "settings.keyboard_mouse", "settings.keyboard_mouse_title",
        "settings.controller", "settings.controller_title",
        "settings.touch_controls", "settings.touch_title",
        "settings.back_to_bindings", "settings.controller_help",
        "settings.controller_capture", "settings.controller_deadzone",
        "settings.controller_sensitivity", "settings.controller_invert_y",
        "settings.controller_vibration", "settings.controller_reset"
    };
    for (const char* key : inputSettingsKeys) {
        require(localization.hasTranslation(Language::English, key),
                "input setting is translated in English");
        require(localization.hasTranslation(Language::SimplifiedChinese, key),
                "input setting is translated in Simplified Chinese");
    }
    require(localization.hasTranslation(Language::English, "settings.frame_rate") &&
            localization.hasTranslation(
                Language::SimplifiedChinese, "settings.frame_rate"),
            "frame-rate setting is translated");
    for (const Language language : languagesByEnglishName()) {
        require(localization.hasTranslation(language, "message.given"),
                "give command feedback is translated");
    }
    constexpr const char* audioSettingsKeys[] = {
        "settings.audio", "settings.audio_title", "settings.master_volume",
        "settings.music_volume", "settings.weather_volume",
        "settings.sound_effects_volume"
    };
    for (const Language language : languagesByEnglishName())
        for (const char* key : audioSettingsKeys)
            require(localization.hasTranslation(language, key),
                    "every audio setting is translated");
    constexpr const char* combatKeys[] = {
        "settings.attack_indicator", "settings.attack_crosshair",
        "settings.attack_hotbar", "settings.attack_off",
        "tooltip.attack_speed"
    };
    for (const Language language : languagesByEnglishName())
        for (const char* key : combatKeys)
            require(localization.hasTranslation(language, key),
                    "combat HUD and tooltip keys are translated");
    for (size_t action = 0; action < INPUT_ACTION_COUNT; ++action)
        require(localization.hasTranslation(
            Language::SimplifiedChinese, "action." + std::to_string(action)),
            "every input action is translated");
    for (uint16_t item = 0; item < static_cast<uint16_t>(ItemId::COUNT); ++item)
        require(localization.hasTranslation(
            Language::SimplifiedChinese, "item." + std::to_string(item)),
            "every item is translated");
    for (size_t index = 0;
         index < static_cast<size_t>(CreativeItemCategory::Count); ++index) {
        const auto& info = creativeCategoryInfo(
            static_cast<CreativeItemCategory>(index));
        require(localization.hasTranslation(Language::English,
                                            info.localizationKey) &&
                localization.hasTranslation(Language::SimplifiedChinese,
                                            info.localizationKey),
                "every creative tab name is translated");
    }
    for (int raw = 0; raw < BIOME_COUNT; ++raw) {
        const std::string key = "biome." +
            std::string(biomeCommandName(static_cast<Biome>(raw)));
        require(localization.hasTranslation(Language::English, key) &&
                localization.hasTranslation(Language::SimplifiedChinese, key),
                "every biome is translated");
    }

    // The language option lists every language sorted by the first letter of
    // its English name, and each code survives the settings round trip.
    const auto& order = languagesByEnglishName();
    require(order.size() == static_cast<size_t>(Language::Count), "language option must list every language");
    std::set<Language> listedLanguages;
    // The documented order uses the base language name (Chinese), while the
    // display label identifies the supported variant as Simplified Chinese.
    const auto sortName=[](Language language)->std::string_view {
        return language==Language::SimplifiedChinese ? "Chinese" : languageEnglishName(language);
    };
    for (size_t index = 0; index < order.size(); ++index) {
        require(listedLanguages.insert(order[index]).second, "duplicate language option");
        require(index == 0 || sortName(order[index-1]) < sortName(order[index]),
                "language option is sorted by its base English language name");
        require(parseLanguage(languageCode(order[index])) == order[index],
                "language code round-trips");
        require(!languageNativeName(order[index]).empty(),
                "every language has a native display name");
    }
    for(size_t index=0;index<order.size();++index)
        require(nextLanguage(order[index])==order[(index+1)%order.size()],
                "language cycling follows the sorted order and wraps around");

    // Every language file must cover the full English key set, and every
    // non-English file must also name every registered item.
    std::unordered_set<std::string> englishKeys;
    nlohmann::json englishJson;
    {
        std::ifstream enFile(root / "assets" / "lang" / "en_us.json");
        nlohmann::json enJson;
        enFile >> enJson;
        require(enJson.is_object(), "en_us.json parses");
        englishJson=enJson;
        for (auto it = enJson.begin(); it != enJson.end(); ++it)
            englishKeys.insert(it.key());
    }
    for (const Language language : order) {
        localization.setLanguage(language);
        require(localization.text("menu.home.singleplayer") !=
                    "[menu.home.singleplayer]",
                "menu strings resolve in every language");
        std::ifstream file(root / "assets" / "lang" /
            (std::string(languageCode(language)) + ".json"));
        nlohmann::json json;
        file >> json;
        require(json.is_object(), "language file parses");
        const auto& extensions=Plugins::mutableContentState().extensions;
        const auto& bundle=extensions.translations.at(std::string(languageCode(language)));
        for(const auto& alias:extensions.translationAliases)
            if(const auto value=bundle.find(alias.second);value!=bundle.end())json[alias.first]=value->second;
        for(const auto& entry:englishJson.items()) {
            require(json.contains(entry.key())&&json[entry.key()].is_string(),"translation has string value");
            const auto value=json[entry.key()].get<std::string>();
            require(!value.empty(),"translation is not empty");
            require(placeholders(value)==placeholders(entry.value().get<std::string>()),
                    "translation preserves positional placeholders");
            require(value.find("\uFFFD")==std::string::npos,"translation has no replacement character");
        }
        const auto& englishBundle=extensions.translations.at("en_us");
        for(const auto& entry:englishBundle) {
            require(bundle.count(entry.first)!=0,"plugin dictionary covers every English key");
            require(placeholders(bundle.at(entry.first))==placeholders(entry.second),
                    "plugin translation preserves placeholders");
        }
        size_t missing = 0;
        for (const std::string& key : englishKeys)
            if (!json.contains(key)) ++missing;
        require(missing == 0, "language file covers every English key");
        if (language == Language::English) continue;
        size_t missingItems = 0;
        for (uint16_t item = 0; item < static_cast<uint16_t>(ItemId::COUNT); ++item)
            if (!json.contains("item." + std::to_string(item))) ++missingItems;
        require(missingItems == 0, "language file names every item");
        for (const char* key : inputSettingsKeys)
            require(localization.hasTranslation(language, key),
                    "input settings are translated in every language");
        for (size_t action = 0; action < INPUT_ACTION_COUNT; ++action)
            require(localization.hasTranslation(
                        language, "action." + std::to_string(action)),
                    "every input action is translated in every language");
        for (uint16_t item = 0; item < static_cast<uint16_t>(ItemId::COUNT); ++item)
            require(localization.hasTranslation(
                        language, "item." + std::to_string(item)),
                    "every item is translated in every language");
        for (int raw = 0; raw < BIOME_COUNT; ++raw)
            require(localization.hasTranslation(language,
                        "biome." + std::string(biomeCommandName(
                            static_cast<Biome>(raw)))),
                    "every biome is translated in every language");
        for (size_t index = 0;
             index < static_cast<size_t>(CreativeItemCategory::Count); ++index)
            require(localization.hasTranslation(language,
                        creativeCategoryInfo(static_cast<CreativeItemCategory>(
                            index)).localizationKey),
                    "every creative tab name is translated in every language");
    }
    localization.setLanguage(Language::English);
    require(localization.text("menu.home.settings") == english.at("menu.home.settings").get<std::string>(),
            "switching back to English restores English strings");

    // Arabic strings are shaped into joined presentation forms and reordered
    // right to left so the left-to-right renderers draw them correctly.
    require(shapeArabic("مرحبا") == "ﺎﺒﺣﺮﻣ",
            "Arabic letters join into presentation forms in display order");
    require(shapeArabic("لا") == "ﻻ",
            "plain lam-alef uses the plain alef ligature");
    require(shapeArabic("لآ")=="\uFEF5" && shapeArabic("لأ")=="\uFEF7" &&
            shapeArabic("لإ")=="\uFEF9" && shapeArabic("بلا")=="\uFEFC\uFE91",
            "all lam-alef variants and final joining retain their letters");
    require(shapeArabic("بَت")=="\uFE96\uFE91\u064E",
            "Arabic vowel marks do not break joining or detach from their base");
    require(shapeArabic("مرحبا\nالعالم")==shapeArabic("مرحبا")+"\n"+shapeArabic("العالم"),
            "Arabic multiline labels retain line order");
    for(const char* text:{"简体中文","日本語","한국어","Русский","Français","...: (42)"})
        require(shapeArabic(text)==text,"non-Arabic text retains its order");
    for(const char* logical:{"العربية","لا","لآ","مرحبا 42","عالم ثالث","عالم 中文"})
        require(logicalArabic(shapeArabic(logical))==logical,"shaped format arguments restore logical order");
    require(shapeArabic("سرعة: 60") == "60 :ﺔﻋﺮﺳ",
            "digits move to the left of shaped Arabic text");
    localization.setLanguage(Language::Arabic);
    const auto arabic=readDictionary(root/"assets/lang/ar_sa.json");
    require(localization.text("menu.home.settings") ==
            shapeArabic(arabic.at("menu.home.settings").get<std::string>()),
            "Arabic UI strings are shaped for display");
    localization.setLanguage(Language::English);

    const auto savedContent=Plugins::mutableContentState();
    for(const auto language:languagesByEnglishName()) {
        localization.setLanguage(language);
        const auto& dictionary=Plugins::mutableContentState().extensions.translations.at(std::string(languageCode(language)));
        const auto expected=language==Language::SimplifiedChinese?chineseOverrides.at("official_heaven:dimension.heaven").get<std::string>():
            dictionary.at("official_heaven:dimension.heaven");
        require(localization.dimensionName(DimensionId::Heaven)==(language==Language::Arabic?shapeArabic(expected):expected),
                "registered dimension name uses each packaged language");
        require(localization.hasTranslation(language,"official_heaven:travel.heaven"),"registered travel label is translated in every registered language");
    }
    localization.setLanguage(Language::Arabic);
    require(localization.format("loading.enter_dimension",{localization.dimensionName(DimensionId::Heaven)})==
            shapeArabic("جارٍ الدخول إلى "+Plugins::mutableContentState().extensions.translations.at("ar_sa").at("official_heaven:dimension.heaven")),
            "formatting a localized Arabic dimension shapes it exactly once");
    Plugins::mutableContentState().extensions.translations["en_us"]["p1_test:english_only"]="English fallback 42";
    localization.setLanguage(Language::SimplifiedChinese);
    require(localization.text("p1_test:english_only")=="English fallback 42","partial plugin dictionary falls back to English");
    localization.setLanguage(Language::Arabic);
    require(localization.text("p1_test:english_only")==shapeArabic("English fallback 42"),"plugin English fallback uses Arabic shaping path");
    Plugins::DimensionContent third;third.key="p1_test:realm";third.name="Third realm";third.nameKey="p1_test:realm_name";
    Plugins::mutableContentState().extensions.dimensions.emplace(3,third);
    Plugins::mutableContentState().extensions.translations["en_us"][third.nameKey]="Third realm";
    Plugins::mutableContentState().extensions.translations["zh_cn"][third.nameKey]="第三维度";
    Plugins::mutableContentState().extensions.translations["ar_sa"][third.nameKey]="عالم ثالث";
    localization.setLanguage(Language::SimplifiedChinese);
    require(localization.dimensionName(static_cast<DimensionId>(3))=="第三维度","third registered dimension uses localized UI name");
    localization.setLanguage(Language::Arabic);
    require(localization.dimensionName(static_cast<DimensionId>(3))==shapeArabic("عالم ثالث"),"third dimension uses Arabic shaping");
    localization.setLanguage(Language::Japanese);
    require(localization.dimensionName(static_cast<DimensionId>(3))=="Third realm","third dimension name falls back to English");
    const auto& aliases=Plugins::mutableContentState().extensions.translationAliases;
    require(!aliases.empty(),"official package preserves historical translation aliases");
    for(const auto& alias:aliases)require(localization.text(alias.first)==localization.text(alias.second),"historical translation alias differs from namespaced value");
    Plugins::mutableContentState()={};
    localization.setLanguage(Language::English);
    require(localization.text("official_heaven:dimension.heaven")=="[official_heaven:dimension.heaven]"&&
            !Plugins::availableItem(ItemId::STARSTEP_SCEPTER),"disabled provider retained translations or content");
    Plugins::mutableContentState()=savedContent;
    localization.setLanguage(Language::English);

    std::string name = "World";
    appendUtf8(name, 0x4E16);
    appendUtf8(name, 0x754C);
    require(name == "World世界" && utf8CodepointCount(name) == 7,
            "UTF-8 append and count support mixed text");
    require(eraseLastUtf8Codepoint(name) && name == "World世",
            "UTF-8 erase removes one complete codepoint");
    const auto malformed = decodeUtf8(std::string("\xE4\xB8", 2));
    require(malformed.size() == 1 && malformed[0] == 0xFFFD,
            "truncated UTF-8 becomes one replacement codepoint");

    const auto fontPath =
        root / "assets" / "fonts" / "noto" / "NotoSansCJKsc-Regular.otf";
    std::ifstream input(fontPath, std::ios::binary);
    require(static_cast<bool>(input), "bundled CJK font exists");
    input.seekg(0, std::ios::end);
    const auto size = input.tellg();
    input.seekg(0, std::ios::beg);
    std::vector<unsigned char> data(static_cast<size_t>(size));
    input.read(reinterpret_cast<char*>(data.data()), size);
    stbtt_fontinfo font{};
    require(stbtt_InitFont(&font, data.data(), 0) != 0,
            "bundled CJK font parses");
    for (uint32_t codepoint : decodeUtf8("简体中文世界"))
        require(stbtt_FindGlyphIndex(&font, static_cast<int>(codepoint)) != 0,
                "bundled font contains representative Chinese glyphs");
    for (uint32_t codepoint : decodeUtf8("Привет한글かなéßñ"))
        require(stbtt_FindGlyphIndex(&font, static_cast<int>(codepoint)) != 0,
                "bundled CJK font covers Cyrillic, Hangul, kana and Latin-1");

    const auto arabicFontPath =
        root / "assets" / "fonts" / "noto" / "NotoNaskhArabic-Regular.ttf";
    std::ifstream arabicInput(arabicFontPath, std::ios::binary);
    require(static_cast<bool>(arabicInput), "bundled Arabic font exists");
    arabicInput.seekg(0, std::ios::end);
    const auto arabicSize = arabicInput.tellg();
    arabicInput.seekg(0, std::ios::beg);
    std::vector<unsigned char> arabicData(static_cast<size_t>(arabicSize));
    arabicInput.read(reinterpret_cast<char*>(arabicData.data()), arabicSize);
    stbtt_fontinfo arabicFont{};
    require(stbtt_InitFont(&arabicFont, arabicData.data(), 0) != 0,
            "bundled Arabic font parses");
    for (uint32_t codepoint : decodeUtf8(shapeArabic("مرحبا بالعالم")))
        if (codepoint >= 128)
            require(stbtt_FindGlyphIndex(&arabicFont, static_cast<int>(codepoint)) != 0,
                    "Arabic font covers every shaped presentation form");

    // Every non-ASCII codepoint of every translation must rasterize from one
    // of the two bundled faces.
    for (const Language language : languagesByEnglishName()) {
        for(const auto& directory:{root/"assets/lang",root/"assets/plugins/official_heaven/lang"}) {
        std::ifstream langFile(directory /
            (std::string(languageCode(language)) + ".json"));
        nlohmann::json langJson;
        langFile >> langJson;
        for (auto it = langJson.begin(); it != langJson.end(); ++it) {
            if (!it.value().is_string()) continue;
            for (uint32_t codepoint : decodeUtf8(it.value().get<std::string>())) {
                if (codepoint < 128) continue;
                require(stbtt_FindGlyphIndex(&font, static_cast<int>(codepoint)) != 0 ||
                        stbtt_FindGlyphIndex(&arabicFont, static_cast<int>(codepoint)) != 0,
                        "every translation glyph resolves in a bundled font");
            }
        }
        }
        // The language option label is built from the in-code native names, so
        // those glyphs must resolve too.
        for (uint32_t codepoint : decodeUtf8(languageNativeName(language))) {
            if (codepoint < 128) continue;
            require(stbtt_FindGlyphIndex(&font, static_cast<int>(codepoint)) != 0 ||
                    stbtt_FindGlyphIndex(&arabicFont, static_cast<int>(codepoint)) != 0,
                    "every native language name resolves in a bundled font");
        }
    }

    for(const auto& file:{root/"assets/plugins/descriptions.json",root/"assets/lang/overrides/zh_cn.json"}) {
        std::ifstream extraInput(file);nlohmann::json extra;extraInput>>extra;
        const auto checkGlyphs=[&](const auto& self,const nlohmann::json& value)->void {
            if(value.is_string())for(uint32_t cp:decodeUtf8(value.get<std::string>()))
                require(cp<128||stbtt_FindGlyphIndex(&font,static_cast<int>(cp))||
                        stbtt_FindGlyphIndex(&arabicFont,static_cast<int>(cp)),"metadata and correction glyphs resolve");
            else if(value.is_object())for(const auto& entry:value.items())self(self,entry.value());
        };
        checkGlyphs(checkGlyphs,extra);
        if(file.filename()=="descriptions.json")for(const auto& plugin:extra.items())
            for(const auto language:languagesByEnglishName())
                require(plugin.value().contains(std::string(languageCode(language))),"official descriptions cover every registered language");
        else for(const auto& entry:extra.items()) {
            const auto& en=Plugins::mutableContentState().extensions.translations.at("en_us");
            require(en.count(entry.key())!=0,"host correction only targets registered provider keys");
            require(placeholders(entry.value().get<std::string>())==placeholders(en.at(entry.key())),"host correction preserves placeholders");
        }
    }
    std::cout << "Localization and UTF-8 tests passed\n";
} catch (...) {
    return TestSupport::reportUnhandledException(__FILE__);
}
