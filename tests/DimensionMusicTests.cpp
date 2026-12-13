#include "TestSupport.h"
#include "audio/AudioSystem.h"
#include "core/AssetStore.h"
#include "core/Utf8Path.h"
#include "plugins/ContentMutation.h"
#include <SDL3/SDL.h>

#include <array>
#include <fstream>

namespace {
void check(bool result, const char* message) {
    if (!result) throw std::runtime_error(message);
}

// Short constant stereo WAVs make even a single sample of the wrong source
// identifiable after gain and interpolation. Use opposite signs per dimension.
void marker(const std::filesystem::path& path, int16_t left, int16_t right) {
    std::ofstream file(path, std::ios::binary);
    auto word = [&](int value) {
        file.put(static_cast<char>(value & 255));
        file.put(static_cast<char>((value >> 8) & 255));
    };
    auto integer = [&](int value) { word(value); word(value >> 16); };
    constexpr int frames = 240;
    file << "RIFF"; integer(36 + frames * 4); file << "WAVEfmt ";
    integer(16); word(1); word(2); integer(24000); integer(96000); word(4); word(16);
    file << "data"; integer(frames * 4);
    for (int i = 0; i < frames; ++i) { word(left); word(right); }
    check(file.good(), "write marker WAV");
}

enum class Expected { Builtin, Plugin, Silent, Alternating };

void capture(const std::filesystem::path& root, Expected expected,
             DimensionId target = DimensionId::Nether) {
    const auto output = root / "mix.raw";
    check(SDL_SetHint(SDL_HINT_AUDIO_DISK_OUTPUT_FILE, pathToUtf8(output).c_str()), "set capture path");
    {
        AssetStore assets(root);
        AudioSystem audio;
        audio.setVolumes(1, 1, 0, 0);
        audio.setMusicDimension(DimensionId::Overworld);
        check(audio.initialize(&assets), "open SDL disk audio");
        SDL_Delay(150);
        audio.setPaused(true);
        audio.setMusicDimension(DimensionId::Nether);
        audio.setMusicDimension(DimensionId::Overworld);
        audio.setMusicDimension(target);
        check(audio.musicDimension() == target, "last paused switch wins");
        audio.setPaused(false);
        SDL_Delay(250);
    }
    std::ifstream file(output, std::ios::binary);
    std::array<float, 2> frame{};
    int overworld = 0, exclusive = 0, silence = 0, switches = 0;
    bool previousLeft = false;
    while (file.read(reinterpret_cast<char*>(frame.data()), sizeof(frame))) {
        const auto [l, r] = frame;
        if (l == 0 && r == 0) {
            if (overworld) ++silence;
        } else if (l > 0 || r > 0) {
            check(l > 0 && r > 0 && !exclusive, "Overworld cannot bleed into Nether music");
            ++overworld;
            silence = 0;
        } else {
            check(overworld && expected != Expected::Silent, "unexpected music source");
            if (expected == Expected::Plugin) check(l < 0 && r < 0, "Nether plugin has priority");
            if (expected == Expected::Builtin) check(l < 0 && r == 0, "only valid Nether track plays");
            if (expected == Expected::Alternating) {
                check((l < 0) != (r < 0), "only one Nether track plays");
                if (exclusive && previousLeft != (l < 0)) {
                    ++switches;
                    check(exclusive == 480 * switches,
                          "complete tracks alternate without repeats");
                    check(-l - r < .0002f, "new song starts with a short amplitude ramp");
                }
                previousLeft = l < 0;
            }
            ++exclusive;
        }
    }
    check(overworld > 480, "capture contains the initial Overworld");
    check((expected == Expected::Silent ? silence : exclusive) > 2400, "capture contains destination output");
    if (expected == Expected::Alternating) check(switches > 3, "multiple complete songs played");
}

void checkRoute(const std::filesystem::path& root) {
    struct Stop {
        std::optional<DimensionId> target;
        int left, right;
    };
    constexpr Stop menu{std::nullopt, 0, 1}, overworld{DimensionId::Overworld, 1, 1},
                   heaven{DimensionId::Heaven, 1, -1}, nether{DimensionId::Nether, -1, -1},
                   first{static_cast<DimensionId>(42), -1, 1},
                   second{static_cast<DimensionId>(1042), 1, 0};
    // Visit every directed edge of the three shipped dimensions and both plugin directions.
    constexpr std::array route{menu, overworld, heaven, nether, heaven, overworld, nether,
                               overworld, first, second, first, heaven, menu};
    const auto output = root / "route.raw";
    check(SDL_SetHint(SDL_HINT_AUDIO_DISK_OUTPUT_FILE, pathToUtf8(output).c_str()), "set route path");
    {
        AssetStore assets(root);
        AudioSystem audio;
        audio.setVolumes(1, 1, 0, 0);
        check(audio.initialize(&assets), "open route audio");
        for (const auto& stop : route) {
            audio.setMusicDimension(stop.target);
            check(audio.musicDimension() == stop.target, "dimension retained");
            SDL_Delay(100);
            audio.setMusicDimension(stop.target);
            SDL_Delay(80);
        }
    }
    std::ifstream file(output, std::ios::binary);
    std::array<float, 2> frame{};
    size_t step = 0;
    int frames = 0;
    float previous = 0;
    while (file.read(reinterpret_cast<char*>(frame.data()), sizeof(frame))) {
        const auto [l, r] = frame;
        if (l == 0 && r == 0) continue;
        const auto matches = [&](const Stop& stop) {
            return l * stop.right == r * stop.left && l * stop.left + r * stop.right > 0;
        };
        if (!matches(route[step])) {
            check(frames > 480 && step + 1 < route.size() && matches(route[step + 1]),
                  "only the next destination may replace the current song");
            ++step;
            frames = 0;
            previous = 0;
        }
        const float gain = l * route[step].left + r * route[step].right;
        check(gain >= previous, "reselecting a dimension must not restart the fade");
        previous = gain;
        ++frames;
    }
    check(step + 1 == route.size() && frames > 480, "all destinations heard in order");
}
}

int main() try {
    check(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "disk", SDL_HINT_OVERRIDE), "use SDL disk audio");
    TestSupport::TemporaryDirectory temp;
    const auto folder = temp.path() / "audio";
    std::filesystem::create_directories(folder);
    marker(folder / "gameplay_calm.wav", 8192, 8192);
    std::ofstream(folder / "nether_fortress.wav") << "invalid WAV";
    capture(temp.path(), Expected::Silent);
    marker(folder / "nether_magma.wav", -8192, 0);
    auto& plugin = Plugins::mutableContentState().extensions.playlists["test:nether"];
    plugin.dimension = static_cast<uint32_t>(DimensionId::Nether);
    plugin.tracks = {folder / "plugin.wav"};
    capture(temp.path(), Expected::Builtin);
    marker(folder / "nether_souls.wav", 0, -8192);
    capture(temp.path(), Expected::Alternating);
    marker(folder / "plugin.wav", -8192, -8192);
    capture(temp.path(), Expected::Plugin);

    auto& playlists = Plugins::mutableContentState().extensions.playlists;
    auto& heaven = playlists["test:heaven"];
    heaven.dimension = static_cast<uint32_t>(DimensionId::Heaven);
    heaven.tracks = {folder / "heaven.wav"};
    auto& first = playlists["test:first"];
    first.dimension = 42;
    first.tracks = {folder / "first.wav"};
    std::ofstream(folder / "first.wav") << "invalid WAV";
    marker(folder / "menu_whimsy.wav", 0, 8192);
    capture(temp.path(), Expected::Silent, DimensionId::Heaven);
    capture(temp.path(), Expected::Silent, static_cast<DimensionId>(42));
    capture(temp.path(), Expected::Silent, static_cast<DimensionId>(1042));

    auto& second = playlists["test:second"];
    second.dimension = 1042;
    second.tracks = {folder / "second.wav"};
    marker(folder / "heaven.wav", 8192, -8192);
    marker(folder / "first.wav", -8192, 8192);
    marker(folder / "second.wav", 8192, 0);
    checkRoute(temp.path());
    return 0;
} catch (...) {
    return TestSupport::reportUnhandledException("dimension music");
}
