#include "audio/AudioSystem.h"
#include "game/GameRules.h"
#include "plugins/ContentQueries.h"
#include "plugins/Runtime.h"

#if !defined(MINECRAFTC_USE_NAMED_MODULES)
#include "core/AssetStore.h"
#endif
#include "debug/Log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <vector>

#if defined(MINECRAFTC_USE_NAMED_MODULES)
import minecraftc.core.asset_store;
#endif

struct AudioSystem::Impl {
    static constexpr int CHANNELS = 2;
    static constexpr int SAMPLE_RATE = 48000;
    static constexpr size_t CALLBACK_FRAMES = 4096;

    SDL_AudioStream* stream = nullptr;
    bool subsystemInitialized = false;
    bool initialized = false;
    bool paused = false;
    struct MusicTrack {
        std::vector<int16_t> samples;
        size_t outputCursor = 0;

        bool available() const { return samples.size() >= 2; }
    };
    struct Playlist {
        std::vector<MusicTrack> tracks;
        bool menu = false;
        bool random = true;
        uint32_t dimension = 0;
        float gap = 0;
        size_t index = 0;
        uint64_t randomState = 1;
        uint32_t gapFrames = 0;
    };
    Playlist menuMusic, overworldMusic, netherMusic;
    std::vector<Playlist> pluginPlaylists;
    // Playlists are fully loaded before streaming. Only change this binding
    // while holding the stream lock, which also serializes the mixer callback.
    Playlist* activeMusic = nullptr;
    float musicFade = 0.0f;
    float musicLevel = 0.0f;
    float netherGain=0,netherLow=0,netherPhase=0,netherAir=0;
    std::atomic<AudioMusicMode> musicTarget{AudioMusicMode::Menu};
    std::atomic<uint32_t> musicDimension{0};
    std::atomic<float> masterVolume{1.0f};
    std::atomic<float> musicVolume{1.0f};
    std::atomic<float> weatherVolume{1.0f};
    std::atomic<float> soundEffectsVolume{1.0f};
    std::atomic<float> rainTarget{0.0f};
    std::atomic<bool> rainReset{false};
    std::atomic<float> thunderPan{0.0f};
    std::atomic<float> thunderVolume{0.0f};
    std::atomic<unsigned> thunderTriggers{0};
    std::atomic<float> explosionPan{0.0f};
    std::atomic<float> explosionVolume{0.0f};
    std::atomic<unsigned> explosionTriggers{0};
    std::atomic<int> combatTrigger{-1};
    std::atomic<int> fishingTrigger{-1};
    std::atomic<int> experienceTrigger{-1};
    float experienceEnvelope=0,experiencePhase=0,experienceFrequency=0,experienceDecay=0;
    std::atomic<int> blockTrigger{-1};
    float blockEnvelope=0,blockPhase=0,blockFrequency=0,blockDecay=0,blockNoise=0;
    float fishingEnvelope = 0, fishingPhase = 0, fishingFrequency = 0;
    float fishingDecay = 0, fishingNoise = 0;
    float rainVolume = 0.0f;
    float rainLowLeft = 0.0f;
    float rainLowRight = 0.0f;
    float rainMidLeft = 0.0f;
    float rainMidRight = 0.0f;
    float rainHighLeft = 0.0f;
    float rainHighRight = 0.0f;
    float rainGust = 0.0f;
    float rainDropEnvelope = 0.0f;
    float rainDropPhase = 0.0f;
    float rainDropFrequency = 1200.0f;
    float rainDropPan = 0.0f;
    float thunderEnvelope = 0.0f;
    float thunderFilter = 0.0f;
    float thunderPhase = 0.0f;
    float explosionEnvelope = 0.0f;
    float explosionFilter = 0.0f;
    float combatEnvelope = 0.0f;
    float combatPhase = 0.0f;
    float combatFrequency = 220.0f;
    float combatDecay = 0.996f;
    float combatNoiseMix = 0.0f;
    uint32_t noiseState = 0x91e10da5u;

    float noise() {
        noiseState = noiseState * 1664525u + 1013904223u;
        return static_cast<float>((noiseState >> 8) & 0xffffu) / 32767.5f - 1.0f;
    }

    static size_t randomTrack(uint64_t& state, size_t trackCount) {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        return static_cast<size_t>(
            (state * 0x2545f4914f6cdd1dULL) % trackCount);
    }

    static void loadPlaylist(Playlist& playlist, const AssetStore& assets,
                             std::initializer_list<const char*> paths, uint64_t seed) {
        playlist.randomState = seed ? seed : 1;
        for (const char* path : paths) {
            try {
                playlist.tracks.push_back(decodeMusic(assets.readBinary(path)));
            } catch (const std::exception& error) {
                LOG_WARN("Skipping music track " << path << ": " << error.what());
            }
        }
    }

    static MusicTrack decodeMusic(const std::vector<uint8_t>& encoded,bool bounded=false) {
        SDL_IOStream* input = SDL_IOFromConstMem(encoded.data(), encoded.size());
        if (!input) throw std::runtime_error(SDL_GetError());
        SDL_AudioSpec sourceSpec{};
        Uint8* source = nullptr;
        Uint32 sourceBytes = 0;
        if (!SDL_LoadWAV_IO(input, true, &sourceSpec, &source, &sourceBytes))
            throw std::runtime_error(SDL_GetError());
        if(bounded){const int bytesPerSample=SDL_AUDIO_BYTESIZE(sourceSpec.format);const double seconds=sourceSpec.freq>0&&sourceSpec.channels>0&&bytesPerSample>0?double(sourceBytes)/(double(sourceSpec.freq)*sourceSpec.channels*bytesPerSample):1e30;
            if(seconds*(SAMPLE_RATE/2)*CHANNELS*sizeof(int16_t)>64*1024*1024){SDL_free(source);throw std::runtime_error("decoded plugin music exceeds 64 MiB");}}
        const SDL_AudioSpec targetSpec{SDL_AUDIO_S16LE, CHANNELS, SAMPLE_RATE / 2};
        Uint8* converted = nullptr;
        int convertedBytes = 0;
        const bool convertedOk = SDL_ConvertAudioSamples(
            &sourceSpec, source, static_cast<int>(sourceBytes),
            &targetSpec, &converted, &convertedBytes);
        SDL_free(source);
        if (!convertedOk) throw std::runtime_error(SDL_GetError());
        MusicTrack track;
        const auto* integers = reinterpret_cast<const int16_t*>(converted);
        track.samples.assign(integers, integers + convertedBytes / sizeof(int16_t));
        SDL_free(converted);
        if (track.samples.size() < 2 || track.samples.size() % CHANNELS != 0)
            throw std::runtime_error("decoded music has an invalid frame count");
        return track;
    }

    static bool mixTrack(MusicTrack& track, float gain, float& left, float& right,
                         bool softenEnds = false) {
        if (!track.available() || gain <= 0.00001f) return false;
        const size_t sourceFrames = track.samples.size() / CHANNELS;
        if (softenEnds) {
            // Each WAV loops seamlessly with itself, but adjacent songs have
            // unrelated phases. Taper the outer 20 ms without overlapping them.
            constexpr size_t ramp = SAMPLE_RATE / 50;
            const size_t edge = std::min(track.outputCursor + 1, sourceFrames * 2 - track.outputCursor);
            if (edge < ramp) gain *= static_cast<float>(edge) / ramp;
        }
        const size_t sourceFrame = (track.outputCursor / 2) % sourceFrames;
        const size_t nextFrame = (sourceFrame + 1) % sourceFrames;
        const float blend = (track.outputCursor & 1u) ? 0.5f : 0.0f;
        const float scale = gain / 32768.0f;
        left += (track.samples[sourceFrame * 2] * (1.0f - blend) +
                 track.samples[nextFrame * 2] * blend) * scale;
        right += (track.samples[sourceFrame * 2 + 1] * (1.0f - blend) +
                  track.samples[nextFrame * 2 + 1] * blend) * scale;
        track.outputCursor = (track.outputCursor + 1) % (sourceFrames * 2);
        return track.outputCursor == 0;
    }

    void render(float* samples, size_t frameCount) {
        const float masterGain = masterVolume.load();
        const float musicGain = musicVolume.load();
        const float weatherGain = weatherVolume.load();
        const float soundEffectsGain = soundEffectsVolume.load();
        if (rainReset.exchange(false)) {
            rainVolume = 0.0f;
            rainLowLeft = rainLowRight = 0.0f;
            rainMidLeft = rainMidRight = 0.0f;
            rainHighLeft = rainHighRight = 0.0f;
            rainGust = rainDropEnvelope = 0.0f;
        }
        if (thunderTriggers.exchange(0) > 0)
            thunderEnvelope = thunderVolume.load();
        if (explosionTriggers.exchange(0) > 0)
            explosionEnvelope = explosionVolume.load();
        const int requestedBlock=blockTrigger.exchange(-1);
        if(requestedBlock>=0) {
            const bool metal=(requestedBlock&1)!=0, opening=(requestedBlock&2)!=0,
                       button=(requestedBlock&4)!=0;
            blockFrequency=button?(opening?1150.f:850.f):metal?(opening?410.f:270.f):(opening?175.f:125.f);
            blockEnvelope=button?.12f:.22f;blockPhase=0;
            blockDecay=button?.994f:metal?.997f:.998f;
            blockNoise=button?.25f:metal?.3f:.58f;
            if (requestedBlock >= 8) {
                static constexpr float frequency[]{740,350,190,240,130,145,110};
                static constexpr float decay[]{.9994f,.9987f,.9990f,.9980f,.9970f,.9986f,.9984f};
                const auto kind = std::clamp(requestedBlock-8,0,6);
                blockFrequency=frequency[kind];blockDecay=decay[kind];blockEnvelope=.28f;blockNoise=kind==0?.08f:kind==2?.75f:.4f;
            }
        }
        const int requestedFishing = fishingTrigger.exchange(-1);
        if (requestedFishing >= 0) {
            static constexpr float frequency[] = {900, 180, 620, 320};
            static constexpr float decay[] = {.9980f, .9987f, .9990f, .9981f};
            static constexpr float noiseMix[] = {.8f, .9f, .35f, .65f};
            const int index = std::clamp(requestedFishing,0,3);
            fishingEnvelope = .22f; fishingPhase = 0;
            fishingFrequency = frequency[index]; fishingDecay = decay[index];
            fishingNoise = noiseMix[index];
        }
        const int requestedExperience=experienceTrigger.exchange(-1);
        if(requestedExperience>=0){experiencePhase=0;experienceFrequency=requestedExperience?660.f:1180.f;
            experienceEnvelope=requestedExperience?.28f:.12f;experienceDecay=requestedExperience?.99978f:.9989f;}
        const int requestedCombat = combatTrigger.exchange(-1);
        if (requestedCombat >= 0) {
            static constexpr float frequencies[] = {
                145.0f, 205.0f, 135.0f, 520.0f, 310.0f, 760.0f, 95.0f};
            static constexpr float envelopes[] = {
                .16f, .20f, .27f, .30f, .25f, .30f, .38f};
            static constexpr float decays[] = {
                .9960f, .9964f, .9970f, .9974f, .9968f, .9972f, .9980f};
            static constexpr float noiseMixes[] = {
                .72f, .35f, .58f, .12f, .42f, .18f, .76f};
            const size_t index = static_cast<size_t>(std::clamp(requestedCombat, 0, 6));
            combatFrequency = frequencies[index];
            combatEnvelope = envelopes[index];
            combatDecay = decays[index];
            combatNoiseMix = noiseMixes[index];
            combatPhase = 0.0f;
        }
        const float pan = std::clamp(thunderPan.load(), -1.0f, 1.0f);
        const float leftPan = std::sqrt(0.5f * (1.0f - pan));
        const float rightPan = std::sqrt(0.5f * (1.0f + pan));
        const float explosionPanValue = std::clamp(explosionPan.load(), -1.0f, 1.0f);
        const float explosionLeft = std::sqrt(0.5f * (1.0f - explosionPanValue));
        const float explosionRight = std::sqrt(0.5f * (1.0f + explosionPanValue));
        const bool nether = musicTarget.load() == AudioMusicMode::Nether;
        const bool rotateNether = activeMusic == &netherMusic && netherMusic.tracks.size() > 1;
        for (size_t frame = 0; frame < frameCount; ++frame) {
            float left = 0.0f;
            float right = 0.0f;
            if (activeMusic) {
                auto& list = *activeMusic;
                musicFade += (1.0f - musicFade) * .000035f;
                if (list.gapFrames) {
                    --list.gapFrames;
                } else if (mixTrack(list.tracks[list.index], musicLevel * musicFade * musicGain,
                                    left, right, rotateNether)) {
                    const size_t count = list.tracks.size();
                    if (rotateNether) {
                        // Choose uniformly from all tracks except the one just heard.
                        list.index = (list.index + 1 + randomTrack(list.randomState, count - 1)) % count;
                    } else {
                        list.index = list.random ? randomTrack(list.randomState, count)
                                                 : (list.index + 1) % count;
                    }
                    list.gapFrames = static_cast<uint32_t>(list.gap * SAMPLE_RATE);
                }
            }

            netherGain+=((nether?1.f:0.f)-netherGain)*.00004f;
            netherLow+=(noise()-netherLow)*.0015f;netherAir+=(noise()-netherAir)*.018f;
            netherPhase+=6.283185307f*37.f/SAMPLE_RATE;if(netherPhase>6.283185307f)netherPhase-=6.283185307f;
            const float ambience=netherGain*(netherLow*.16f+netherAir*.025f+std::sin(netherPhase)*.009f)*soundEffectsGain;
            left+=ambience;right+=ambience*.94f;
            rainVolume += (rainTarget.load() - rainVolume) * 0.0008f;
            const float whiteLeft = noise();
            const float whiteRight = noise();
            rainLowLeft += (whiteLeft - rainLowLeft) * 0.012f;
            rainLowRight += (whiteRight - rainLowRight) * 0.012f;
            rainMidLeft += (whiteLeft - rainMidLeft) * 0.070f;
            rainMidRight += (whiteRight - rainMidRight) * 0.070f;
            rainHighLeft += (whiteLeft - rainHighLeft) * 0.16f;
            rainHighRight += (whiteRight - rainHighRight) * 0.16f;
            rainGust += (noise() - rainGust) * 0.000025f;
            const float gust = 0.82f + rainGust * 0.16f;
            float rainLeft = ((rainMidLeft - rainLowLeft) * 0.095f +
                              (rainHighLeft - rainMidLeft) * 0.028f +
                              rainLowLeft * 0.020f) * gust;
            float rainRight = ((rainMidRight - rainLowRight) * 0.095f +
                               (rainHighRight - rainMidRight) * 0.028f +
                               rainLowRight * 0.020f) * gust;
            if (rainDropEnvelope < 0.0001f && noise() > 0.99945f) {
                rainDropEnvelope = 0.052f;
                rainDropFrequency = 850.0f + (noise() + 1.0f) * 520.0f;
                rainDropPan = noise() * 0.72f;
            }
            rainDropPhase += 6.283185307f * rainDropFrequency /
                             static_cast<float>(SAMPLE_RATE);
            if (rainDropPhase > 6.283185307f) rainDropPhase -= 6.283185307f;
            rainDropFrequency *= 0.99993f;
            const float drop = std::sin(rainDropPhase) * rainDropEnvelope;
            rainDropEnvelope *= 0.9948f;
            rainLeft += drop * std::sqrt(0.5f * (1.0f - rainDropPan));
            rainRight += drop * std::sqrt(0.5f * (1.0f + rainDropPan));
            rainLeft *= rainVolume;
            rainRight *= rainVolume;

            const float thunderNoise = noise();
            thunderFilter += (thunderNoise - thunderFilter) * 0.012f;
            thunderPhase += 6.283185307f * 48.0f /
                            static_cast<float>(SAMPLE_RATE);
            if (thunderPhase > 6.283185307f)
                thunderPhase -= 6.283185307f;
            const float thunder = (thunderFilter * 0.72f +
                std::sin(thunderPhase) * 0.28f) * thunderEnvelope;
            thunderEnvelope *= 0.99986f;
            if (thunderEnvelope < 0.0001f) thunderEnvelope = 0.0f;
            const float explosionNoise = noise();
            explosionFilter += (explosionNoise - explosionFilter) * .045f;
            const float explosion = (explosionNoise * .42f + explosionFilter * .78f) *
                                    explosionEnvelope;
            explosionEnvelope *= .9989f;
            if (explosionEnvelope < .0001f) explosionEnvelope = 0.0f;
            combatPhase += 6.283185307f * combatFrequency /
                           static_cast<float>(SAMPLE_RATE);
            if (combatPhase > 6.283185307f) combatPhase -= 6.283185307f;
            combatFrequency *= 0.99994f;
            const float combat = (std::sin(combatPhase) * (1.0f - combatNoiseMix) +
                                  noise() * combatNoiseMix) * combatEnvelope;
            combatEnvelope *= combatDecay;
            if (combatEnvelope < .0001f) combatEnvelope = 0.0f;
            fishingPhase += 6.283185307f * fishingFrequency / SAMPLE_RATE;
            if (fishingPhase > 6.283185307f) fishingPhase -= 6.283185307f;
            const float fishing = (std::sin(fishingPhase) * (1-fishingNoise) +
                noise() * fishingNoise) * fishingEnvelope;
            fishingEnvelope *= fishingDecay;
            if (fishingEnvelope < .0001f) fishingEnvelope = 0;
            experiencePhase+=6.283185307f*experienceFrequency/SAMPLE_RATE;
            if(experiencePhase>6.283185307f)experiencePhase-=6.283185307f;
            const float experienceSound=(std::sin(experiencePhase)+.30f*std::sin(experiencePhase*2.5f))*experienceEnvelope;
            experienceEnvelope*=experienceDecay;if(experienceEnvelope<.0001f)experienceEnvelope=0;
            blockPhase+=6.283185307f*blockFrequency/SAMPLE_RATE;
            if(blockPhase>6.283185307f)blockPhase-=6.283185307f;
            const float blockSound=(std::sin(blockPhase)*(1-blockNoise)+noise()*blockNoise)*blockEnvelope;
            blockEnvelope*=blockDecay;
            if(blockEnvelope<.0001f)blockEnvelope=0;
            samples[frame * 2] = std::clamp(masterGain * (
                left + (rainLeft + thunder * leftPan) * weatherGain +
                    (explosion * explosionLeft + (combat + fishing + blockSound + experienceSound) * .707f) * soundEffectsGain),
                -1.0f, 1.0f);
            samples[frame * 2 + 1] =
                std::clamp(masterGain * (right +
                               (rainRight + thunder * rightPan) * weatherGain +
                               (explosion * explosionRight + (combat + fishing + blockSound + experienceSound) * .707f) *
                                   soundEffectsGain),
                           -1.0f, 1.0f);
        }
    }

    static void SDLCALL callback(void* userdata, SDL_AudioStream* stream,
                                 int additionalAmount, int) {
        auto* self = static_cast<Impl*>(userdata);
        std::array<float, CALLBACK_FRAMES * CHANNELS> samples{};
        int framesRemaining = std::max(0, additionalAmount) /
                              static_cast<int>(sizeof(float) * CHANNELS);
        while (framesRemaining > 0) {
            const size_t frames = std::min(
                static_cast<size_t>(framesRemaining), CALLBACK_FRAMES);
            self->render(samples.data(), frames);
            const int bytes = static_cast<int>(frames * CHANNELS * sizeof(float));
            if (!SDL_PutAudioStreamData(stream, samples.data(), bytes)) return;
            framesRemaining -= static_cast<int>(frames);
        }
    }
};

AudioSystem::AudioSystem() : m_impl(std::make_unique<Impl>()) {}

AudioSystem::~AudioSystem() {
    if (m_impl->stream) SDL_DestroyAudioStream(m_impl->stream);
    if (m_impl->subsystemInitialized) SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

bool AudioSystem::initialize(const AssetStore* assets) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        LOG_WARN("SDL audio unavailable; game audio disabled: " << SDL_GetError());
        return false;
    }
    m_impl->subsystemInitialized = true;
    if (assets) {
        const uint64_t seed = SDL_GetTicksNS() ^
            (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(m_impl.get())) << 1);
        Impl::loadPlaylist(m_impl->menuMusic, *assets, {
            "audio/menu_whimsy.wav", "audio/menu_spark.wav"
        }, seed ^ 0x8a5cd789635d2dffULL);
        Impl::loadPlaylist(m_impl->overworldMusic, *assets, {
            "audio/gameplay_calm.wav", "audio/overworld_solitude.wav",
            "audio/overworld_horizon.wav", "audio/overworld_nightfall.wav"
        }, seed ^ 0xd1b54a32d192ed03ULL);
        Impl::loadPlaylist(m_impl->netherMusic, *assets, {
            "audio/nether_magma.wav", "audio/nether_souls.wav", "audio/nether_fortress.wav"
        }, seed ^ 0x94d049bb133111ebULL);
    }
    size_t pluginMusicBytes = 0;
    for (const auto& [key, registered] : Plugins::content().extensions.playlists) {
        try {
            Impl::Playlist playlist;
            playlist.menu = registered.menu;
            playlist.dimension = registered.dimension;
            playlist.random = registered.random;
            playlist.gap = registered.gap;
            size_t bytes = 0;
            for (const auto& path : registered.tracks) {
                auto track = Impl::decodeMusic(AssetStore::readPath(path), true);
                bytes += track.samples.size() * sizeof(int16_t);
                if (pluginMusicBytes + bytes > 128 * 1024 * 1024)
                    throw std::runtime_error("decoded plugin music exceeds global 128 MiB budget");
                playlist.tracks.push_back(std::move(track));
            }
            if (playlist.tracks.empty()) continue;
            m_impl->pluginPlaylists.push_back(std::move(playlist));
            pluginMusicBytes += bytes;
        } catch (const std::exception& error) {
            LOG_WARN("Plugin playlist unavailable: " << key << ": " << error.what());
        }
    }
    setMusicMode(m_impl->musicTarget.load(), m_impl->musicDimension.load());
    const SDL_AudioSpec spec{SDL_AUDIO_F32, Impl::CHANNELS, Impl::SAMPLE_RATE};
    m_impl->stream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, Impl::callback, m_impl.get());
    const bool streamReady = m_impl->stream &&
        (m_impl->paused || SDL_ResumeAudioStreamDevice(m_impl->stream));
    if (!streamReady) {
        LOG_WARN("SDL audio device unavailable; game audio disabled: " <<
                 SDL_GetError());
        if (m_impl->stream) {
            SDL_DestroyAudioStream(m_impl->stream);
            m_impl->stream = nullptr;
        }
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        m_impl->subsystemInitialized = false;
        return false;
    }
    m_impl->initialized = true;
    LOG_INFO("SDL game audio initialized at 48 kHz stereo (menu music=" <<
             m_impl->menuMusic.tracks.size() << "/2, overworld music=" <<
             m_impl->overworldMusic.tracks.size() << "/4, nether music=" <<
             m_impl->netherMusic.tracks.size() << "/3, plugin playlists=" <<
             m_impl->pluginPlaylists.size() << ")");
    return true;
}

void AudioSystem::setPaused(bool paused) {
    if (m_impl->paused == paused) return;
    if (!m_impl->initialized || !m_impl->stream) {
        m_impl->paused = paused;
        return;
    }
    const bool changed = paused
        ? SDL_PauseAudioStreamDevice(m_impl->stream)
        : SDL_ResumeAudioStreamDevice(m_impl->stream);
    if (!changed) {
        LOG_WARN("Could not " << (paused ? "pause" : "resume")
                 << " SDL audio: " << SDL_GetError());
        return;
    }
    m_impl->paused = paused;
}

bool AudioSystem::paused() const {
    if (m_impl->initialized && m_impl->stream)
        return SDL_AudioStreamDevicePaused(m_impl->stream);
    return m_impl->paused;
}

void AudioSystem::setMusicMode(AudioMusicMode mode, uint32_t dim) {
    constexpr auto nether = static_cast<uint32_t>(DimensionId::Nether);
    if (mode == AudioMusicMode::Nether) dim = nether;
    if (mode != AudioMusicMode::Menu && dim == nether) mode = AudioMusicMode::Nether;
    auto* stream = m_impl->stream;
    if (stream && mode == musicMode() && dim == musicDimension()) return;

    auto* playlist = mode == AudioMusicMode::Menu ? &m_impl->menuMusic
                   : mode == AudioMusicMode::Nether ? &m_impl->netherMusic
                   : &m_impl->overworldMusic;
    float level = mode == AudioMusicMode::Menu ? .72f : .68f;
    for (auto& plugin : m_impl->pluginPlaylists) {
        if (plugin.menu == (mode == AudioMusicMode::Menu) &&
            (plugin.menu || plugin.dimension == dim)) {
            playlist = &plugin;
            level = .70f;
            break;
        }
    }

    if (stream && !SDL_LockAudioStream(stream)) {
        LOG_WARN("Could not lock music stream: " << SDL_GetError());
        return;
    }
    // Drop queued audio on Nether transitions, including a switch while paused.
    // No callback can submit the previous dimension's audio after the clear.
    if (stream && (mode == AudioMusicMode::Nether || musicMode() == AudioMusicMode::Nether)
        && !SDL_ClearAudioStream(stream))
        LOG_WARN("Could not clear old dimension audio: " << SDL_GetError());
    m_impl->musicDimension = dim;
    m_impl->musicTarget = mode;
    m_impl->musicLevel = level;
    m_impl->musicFade = 0;
    m_impl->activeMusic = playlist->tracks.empty() ? nullptr : playlist;
    if (m_impl->activeMusic) {
        playlist->index = playlist->random
            ? Impl::randomTrack(playlist->randomState, playlist->tracks.size()) : 0;
        playlist->gapFrames = 0;
        for (auto& track : playlist->tracks) track.outputCursor = 0;
    }
    if (stream) SDL_UnlockAudioStream(stream);
}

AudioMusicMode AudioSystem::musicMode() const {
    return m_impl->musicTarget.load();
}
uint32_t AudioSystem::musicDimension() const {return m_impl->musicDimension.load();}

void AudioSystem::setVolumes(float master, float music, float weather,
                             float soundEffects) {
    m_impl->masterVolume = std::clamp(master, 0.0f, 1.0f);
    m_impl->musicVolume = std::clamp(music, 0.0f, 1.0f);
    m_impl->weatherVolume = std::clamp(weather, 0.0f, 1.0f);
    m_impl->soundEffectsVolume = std::clamp(soundEffects, 0.0f, 1.0f);
}

float AudioSystem::masterVolume() const { return m_impl->masterVolume.load(); }
float AudioSystem::musicVolume() const { return m_impl->musicVolume.load(); }
float AudioSystem::weatherVolume() const { return m_impl->weatherVolume.load(); }
float AudioSystem::soundEffectsVolume() const {
    return m_impl->soundEffectsVolume.load();
}

void AudioSystem::setRainVolume(float volume) {
    m_impl->rainTarget = std::clamp(volume, 0.0f, 1.0f);
}

void AudioSystem::stopRain() {
    m_impl->rainTarget = 0.0f;
    m_impl->rainReset = true;
}

void AudioSystem::playThunder(float pan, float volume) {
    if (!m_impl->initialized) return;
    m_impl->thunderPan = std::clamp(pan, -1.0f, 1.0f);
    m_impl->thunderVolume = std::clamp(volume, 0.0f, 1.0f);
    ++m_impl->thunderTriggers;
}

void AudioSystem::playExplosion(float pan, float volume) {
    if (!m_impl->initialized) return;
    m_impl->explosionPan = std::clamp(pan, -1.0f, 1.0f);
    m_impl->explosionVolume = std::clamp(volume, 0.0f, 1.0f);
    ++m_impl->explosionTriggers;
}

void AudioSystem::playFishing(FishingSound sound) {
    if (!m_impl->initialized) return;
    m_impl->fishingTrigger = static_cast<int>(sound);
}

void AudioSystem::playExperience(bool levelUp) {
    if(m_impl->initialized)m_impl->experienceTrigger=levelUp?1:0;
}

void AudioSystem::playCombat(CombatSound sound) {
    if (!m_impl->initialized) return;
    m_impl->combatTrigger = static_cast<int>(sound);
}

bool AudioSystem::available() const { return m_impl->initialized; }

void AudioSystem::playBlockInteraction(bool metal,bool opening,bool button) {
    if(!m_impl->initialized)return;
    m_impl->blockTrigger=(metal?1:0)+(opening?2:0)+(button?4:0);
}

void AudioSystem::playWorkstation(uint8_t kind) {
    if (!m_impl->initialized || kind > 6) return;
    m_impl->blockTrigger = 8 + kind;
}
