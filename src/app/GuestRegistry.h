#pragma once

#include "app/LanPlayerRuntime.h"
#include "network/StateProtocol.h"

#include <map>
#include <memory>
#include <ranges>
#include <string_view>

struct DimensionSimulation;

// Owns admitted players, independently of transport connections. Borrowed
// references are valid until removal. Never mutate membership during iteration.
class GuestRegistry {
public:
    void open(const std::filesystem::path& directory);
    void clear();
    bool accepts(const Lan::Identity& identity) const;
    Lan::PlayerProfile load(const Lan::Identity& identity, GameMode mode, glm::ivec3 spawn) const;
    LanPlayerRuntime& admit(uint64_t id, std::unique_ptr<LanPlayerRuntime> guest, Difficulty difficulty);
    void save(LanPlayerRuntime& guest, DimensionSimulation& runtime, glm::ivec3 spawn) const;
    void remove(uint64_t id);

    size_t size() const { return players.size(); }
    bool contains(uint64_t id) const { return players.contains(id); }
    LanPlayerRuntime* find(uint64_t id);
    const LanPlayerRuntime* find(uint64_t id) const;
    const LanPlayerRuntime* firstIn(DimensionId dimension) const;
    bool bedOccupied(DimensionId dimension, glm::ivec3 bed) const;
    std::vector<Lan::RoomPlayer> roster(const std::string& host, DimensionId dimension) const;
    void appendTargets(std::string_view selector, std::vector<std::pair<std::string, Player*>>& targets);

    // Peer order is part of input dispatch and LOD fairness. Do not expose
    // the owning pointers or allow callers to replace a runtime.
    auto ordered() {
        return players | std::views::transform([](auto& entry) {
            return std::pair<uint64_t, LanPlayerRuntime&>{entry.first, *entry.second};
        });
    }
    auto ordered() const {
        return players | std::views::transform([](const auto& entry) {
            return std::pair<uint64_t, const LanPlayerRuntime&>{entry.first, *entry.second};
        });
    }
    uint64_t nextAfter(uint64_t id) const;

private:
    std::map<uint64_t, std::unique_ptr<LanPlayerRuntime>> players;
    std::optional<Lan::ProfileStore> profiles;
};
