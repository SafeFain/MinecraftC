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

void capture(const std::filesystem::path& root, Expected expected) {
    const auto output = root / "mix.raw";
    check(SDL_SetHint(SDL_HINT_AUDIO_DISK_OUTPUT_FILE, pathToUtf8(output).c_str()), "set capture path");
    constexpr auto nether = static_cast<uint32_t>(DimensionId::Nether);
    {
        AssetStore assets(root);
        AudioSystem audio;
        audio.setVolumes(1, 1, 0, 0);
        audio.setMusicMode(AudioMusicMode::Overworld);
        check(audio.initialize(&assets), "open SDL disk audio");
        SDL_Delay(150);
        audio.setPaused(true);
        audio.setMusicMode(AudioMusicMode::Nether);
        audio.setMusicMode(AudioMusicMode::Overworld);
        audio.setMusicMode(AudioMusicMode::Overworld, nether);
        check(audio.musicMode() == AudioMusicMode::Nether && audio.musicDimension() == nether,
              "explicit dimension overrides generic gameplay mode");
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
    check((expected == Expected::Silent ? silence : exclusive) > 2400, "capture contains Nether output");
    if (expected == Expected::Alternating) check(switches > 3, "multiple complete songs played");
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
    return 0;
} catch (...) {
    return TestSupport::reportUnhandledException("dimension music");
}
