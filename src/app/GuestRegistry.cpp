#include "app/GuestRegistry.h"

#include "app/DimensionSimulation.h"

#include <stdexcept>
#include <utility>

void GuestRegistry::open(const std::filesystem::path& directory) {
    if (!players.empty()) throw std::logic_error("Cannot replace profiles while players are admitted");
    profiles.emplace(directory);
}

void GuestRegistry::clear() {
    players.clear();
    profiles.reset();
}

bool GuestRegistry::accepts(const Lan::Identity& identity) const {
    return profiles && profiles->accepts(identity);
}

Lan::PlayerProfile GuestRegistry::load(const Lan::Identity& identity, GameMode mode, glm::ivec3 spawn) const {
    if (!profiles) throw std::logic_error("Missing guest profile store");
    auto saved = profiles->load(identity);
    Lan::PlayerProfile profile;
    if (saved) profile = std::move(*saved);
    else {
        profile.identity = identity;
        profile.mode = mode;
        profile.positions[0] = glm::dvec3(spawn) + glm::dvec3(.5, 1.01, .5);
        profile.positioned[0] = true;
    }
    profile.identity.nickname = identity.nickname;
    return profile;
}

LanPlayerRuntime& GuestRegistry::admit(uint64_t id, std::unique_ptr<LanPlayerRuntime> guest, Difficulty difficulty) {
    if (!profiles || !guest || !id || contains(id)) throw std::logic_error("Invalid guest admission");
    guest->player.configureRules(guest->profile.mode, difficulty);
    guest->player.setRoomPlayerId(id);
    guest->dead = guest->player.isSurvival() && guest->player.survivalStats().dead();
    // An initial profile write must succeed before callbacks can see the player.
    profiles->save(guest->profile);
    return *players.emplace(id, std::move(guest)).first->second;
}

void GuestRegistry::save(LanPlayerRuntime& guest, DimensionSimulation& runtime, glm::ivec3 spawn) const {
    auto& profile = guest.profile;
    auto savedPosition=guest.player.getPosition();
    if(runtime.entities.riding(guest.player.roomPlayerId())) {
        const auto safe=profile.safePositions.find(static_cast<uint32_t>(profile.dimension));
        savedPosition=safe!=profile.safePositions.end()?safe->second:runtime.world.generator().sampleDimensionSpawn().value_or(glm::dvec3(spawn)+glm::dvec3(.5,.01,.5));
    }
    profile.positions[static_cast<size_t>(profile.dimension)] = savedPosition;
    profile.positioned[static_cast<size_t>(profile.dimension)] = true;
    profile.mode = guest.player.gameMode();
    profile.inventory = guest.player.inventory();
    profile.cursor = guest.window.cursor(); profile.crafting = guest.window.crafting();
    profile.workstationInputs = guest.window.recoveredWorkstationInputs;
    if (guest.window.workstation) for (size_t i = 0; i < 2; ++i) profile.workstationInputs[i] = guest.window.workstation->chest[i];
    const auto& stats = guest.player.survivalStats();
    profile.health = stats.health(); profile.hunger = stats.hunger();
    profile.saturation = stats.saturation(); profile.exhaustion = stats.exhaustion();
    profile.foodTickTimer = stats.foodTickTimer();
    profile.effects=guest.player.statusEffects().active();
    profile.experience=guest.player.experience(); profile.enchantmentSeed=guest.player.enchantmentSeed;
    profiles->save(profile);
}

void GuestRegistry::remove(uint64_t id) {
    players.erase(id);
}

const LanPlayerRuntime* GuestRegistry::find(uint64_t id) const {
    const auto it = players.find(id);
    return it == players.end() ? nullptr : it->second.get();
}

LanPlayerRuntime* GuestRegistry::find(uint64_t id) {
    const auto it = players.find(id);
    return it == players.end() ? nullptr : it->second.get();
}

uint64_t GuestRegistry::nextAfter(uint64_t id) const {
    if (players.empty()) return 0;
    const auto it = players.upper_bound(id);
    return (it == players.end() ? players.begin() : it)->first;
}

const LanPlayerRuntime* GuestRegistry::firstIn(DimensionId dimension) const {
    for (auto [id, guest] : ordered())
        if (guest.profile.dimension == dimension) return &guest;
    return nullptr;
}

bool GuestRegistry::bedOccupied(DimensionId dimension, glm::ivec3 bed) const {
    for (auto [id, guest] : ordered())
        if (guest.profile.dimension == dimension && guest.sleep && guest.bed == bed) return true;
    return false;
}

std::vector<Lan::RoomPlayer> GuestRegistry::roster(const std::string& host, DimensionId dimension) const {
    std::vector<Lan::RoomPlayer> result{{0, host, dimension}};
    for (auto [id, guest] : ordered())
        result.push_back({id, guest.profile.identity.nickname, guest.profile.dimension});
    return result;
}

void GuestRegistry::appendTargets(std::string_view selector, std::vector<std::pair<std::string, Player*>>& targets) {
    if (selector == "@s") return;
    for (auto [id, guest] : ordered()) {
        const auto& name = guest.profile.identity.nickname;
        if (selector == "@a" || selector == name) targets.emplace_back(name, &guest.player);
    }
}
