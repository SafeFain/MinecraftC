#pragma once

#include <memory>
#include <cstdint>
#include <optional>

class AssetStore;
enum class DimensionId : uint32_t;

enum class FishingSound { Cast, Splash, Bite, Reel };

enum class CombatSound {
    Miss, Weak, Strong, Critical, Sweep, ShieldBlock, ShieldBreak
};

class AudioSystem {
public:
    AudioSystem();
    ~AudioSystem();

    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;

    bool initialize(const AssetStore* assets = nullptr);
    void setPaused(bool paused);
    bool paused() const;
    // nullopt selects the menu. Every dimension, including plugin IDs, has its own binding.
    void setMusicDimension(std::optional<DimensionId> dimension);
    std::optional<DimensionId> musicDimension() const;
    void setVolumes(float master, float music, float weather, float soundEffects);
    float masterVolume() const;
    float musicVolume() const;
    float weatherVolume() const;
    float soundEffectsVolume() const;
    void setRainVolume(float volume);
    void stopRain();
    void playThunder(float pan, float volume);
    void playExplosion(float pan, float volume);
    void playFishing(FishingSound sound);
    void playCombat(CombatSound sound);
    void playExperience(bool levelUp);
    void playWorkstation(uint8_t kind);
    void playBlockInteraction(bool metal, bool opening, bool button);
    bool available() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
