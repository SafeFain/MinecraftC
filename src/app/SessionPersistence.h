#pragma once

#include "app/CheckpointPublisher.h"
#include "game/WorldMetadata.h"
#include <filesystem>
#include <functional>
#include <memory>

class DimensionManager;
class GuestRegistry;
class InventoryController;
class Player;
class SaveStore;
class ThreadPool;
struct DimensionSimulation;
struct EntityPlayerView;

// The primary store outlives all dimension I/O. Capture borrows live state
// synchronously. Only the detached partition writer survives this call.
class SessionPersistence {
public:
    SessionPersistence();
    ~SessionPersistence();
    void open(SaveStore selected);
    void detach(DimensionManager&, Player&);
    DimensionSimulation& prepare(DimensionManager&, DimensionId, const std::filesystem::path& replicaRoot = {});
    const SaveStore* store() const { return saveStore.get(); }
    bool attached() const { return saveStore != nullptr; }
    std::filesystem::path directory() const;
    bool transferPending() const;
    bool canCheckpoint() const;
    const WorldMetadata& metadata() const { return worldMetadata; }
    void setMode(GameMode mode) { worldMetadata.gameMode = mode; }
    void setRule(GameRuleId, GameRuleValue);
    void setTimePolicy(uint32_t id, uint32_t seconds, uint32_t advancing);
    void setBed(DimensionId id, const glm::ivec3& bed);
    void setSpawn(glm::dvec3 position);
    void publishSpawn(glm::dvec3 position, DimensionSimulation&);
    void restoreSafePosition(DimensionId id);
    void beginReplica(WorldMetadata description);
    void updateReplica(DimensionId, uint32_t dayDuration, const GameRuleSet&, Difficulty);
    WorldMetadata::DimensionState& state(DimensionId id) {
        return worldMetadata.dimensions[static_cast<uint32_t>(id)];
    }

    struct PortalState { double inside = 0; float cooldown = 0, retry = 0; };
    struct Snapshot {
        DimensionId dimension;
        DimensionManager& dimensions;
        Player& player;
        const InventoryController& window;
        HostSimulationState::Fishing fishing;
        PortalState portal;
    };
    void restorePlayer(Player&, InventoryController&) const;
    void loadPosition(DimensionId, Player&, DimensionSimulation&);
    void recordPosition(DimensionId, Player&, DimensionSimulation&);
    void collect(const Snapshot&);
    void writeMetadata();
    using Occupants = std::function<std::vector<EntityPlayerView>(DimensionId)>;
    void capture(const Snapshot&, const Occupants&, ThreadPool&, GuestRegistry&);

    bool due(float elapsed) const { return attached() && checkpoints.due(elapsed); }
    bool elapse(float elapsed, bool ready) { return checkpoints.elapse(elapsed, ready && attached()); }
    bool pending() const { return checkpoints.pending(); }
    void resetTimer() { checkpoints.reset(); }
    void finish() { checkpoints.finish(); }
    void advance(const std::function<void()>& onError);

private:
    std::unique_ptr<SaveStore> saveStore;
    WorldMetadata worldMetadata;
    CheckpointPublisher checkpoints;
};
