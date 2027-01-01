#include "app/GameSession.h"
#include "world/WorldRuntime.h"
#include "network/LodProtocol.h"

void GameSession::pollReplicaLod() {
    replica.lod().poll(world().presentation.selectedLodTiles(), [&](const LodTileKey& key, uint64_t revision) {
        Lan::LodUpdate request;
        request.dimension = dimension;
        request.epoch = replica.epoch();
        request.key = key;
        request.revision = revision;
        return lanClient.send({Lan::MessageType::LodRequest, 0, Lan::encodeLodUpdate(request, false)});
    });
}
