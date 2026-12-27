#include "app/GameSession.h"
#include "debug/Log.h"

void GameSession::detachSaveStore() {
    closeLanRoom();
    closeReplica();
    portalStates.clear();
    pendingRespawn = false;
    player.clearPluginCooldowns();
    persistence.detach(dimensions, player);
    dimension = DimensionId::Overworld;
    updateLanInterests();
}

SessionPersistence::Snapshot GameSession::saveSnapshot() {
    const auto portal = portalStates.find(0);
    return {dimension, dimensions, player, hostWindow, fishing.capture(fishingSlot, fishingRodDamage),
            portal == portalStates.end() ? SessionPersistence::PortalState{} : portal->second};
}

void GameSession::saveMetadata() {
    persistence.collect(saveSnapshot());
    persistence.writeMetadata();
}

void GameSession::captureSave() {
    persistence.finish();
    finishPendingTick();
    // Finishing a tick can trigger travel, an entity transfer or a plugin fault.
    if (tickInProgress() || !persistence.canCheckpoint()) return;
    persistence.capture(saveSnapshot(), [this](DimensionId id) { return occupants(id); }, threadPool, guests);
}

void GameSession::requestAutosave(const std::function<void()>& onError) {
    if (!terrainGenerated || persistence.pending() || !persistence.canCheckpoint()) return;
    try {
        captureSave();
    } catch (const std::exception& error) {
        LOG_ERROR("Autosave snapshot failed: " << error.what());
        if (onError) onError();
    }
}

void GameSession::advanceAutosave(const std::function<void()>& onError) {
    persistence.advance(onError);
}

void GameSession::saveNow(const std::function<void()>& onError) {
    if ((!terrainGenerated && !hostingLan()) || !persistence.canCheckpoint()) return;
    try {
        captureSave();
        persistence.finish();
    } catch (const std::exception& error) {
        LOG_ERROR("Could not save world: " << error.what());
        if (onError) onError();
    }
}
