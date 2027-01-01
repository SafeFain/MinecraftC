#include "app/HostReplication.h"
#include "world/WorldRuntime.h"
#include "world/ChunkCoordinates.h"

#include "app/DimensionSimulation.h"
#include "app/GuestRegistry.h"
#include "debug/Log.h"
#include "network/EntityProtocol.h"
#include "network/PistonProtocol.h"
#include "plugins/ContentQueries.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace {
bool inRadius(int cx, int cz, int radius, int x, int z) {
    const int64_t dx = int64_t{x} - cx, dz = int64_t{z} - cz;
    return std::abs(dx) <= radius && std::abs(dz) <= radius &&
           dx * dx + dz * dz <= int64_t{radius} * radius;
}

Lan::PlayerView playerView(uint64_t id, const std::string& nickname, const Player& player,
                           const FishingView& fishing, glm::vec3 sleepFacing) {
    Lan::PlayerView result;
    result.id = id;
    result.nickname = nickname;
    result.position = player.getPosition();
    result.yaw = std::remainder(player.getYaw(), 360.0f);
    result.pitch = player.getPitch();
    result.selected = static_cast<uint8_t>(player.selectedSlot());
    result.mode = player.gameMode();
    result.flying = player.isFlying();
    result.visual = player.visualState();
    result.mainhand = player.activeItem();
    result.offhand = player.inventory().offhand();
    result.fishing = fishing;
    result.sleepFacing = sleepFacing;
    return result;
}
}

void HostReplication::observe(ITransactionSource& world, DimensionId id) {
    world.setTransactionSink([this, id](ChunkGroup chunks) {
        pending[id].push_back(std::move(chunks));
    });
    world.setBlockMutationCallback([this, id](int x, int z, uint64_t revision, uint32_t slot,
                                             BlockId block, bool persistent) {
        journal.record({id, x, z}, revision, {slot, static_cast<uint16_t>(block)});
        if (!persistent) return;
        for (auto [peer, guest] : guests.ordered())
            if (guest.profile.dimension == id) guest.lodSubscriptions.invalidateChunk(x, z);
    });
}

void HostReplication::requestChunk(LanPlayerRuntime& guest, const Lan::Bytes& payload) {
    Lan::Reader reader(payload);
    if (reader.u8() != 1) throw Lan::ProtocolError("Unknown chunk request schema");
    const auto requestedDimension = Lan::readDimension(reader);
    const uint64_t epoch = reader.u64();
    const int x = static_cast<int32_t>(reader.u32()), z = static_cast<int32_t>(reader.u32());
    reader.finish();
    const auto position = guest.player.getPosition();
    if (requestedDimension == guest.profile.dimension && epoch == guest.chunkEpoch &&
        inRadius(ChunkCoordinates::worldToChunkX(position.x), ChunkCoordinates::worldToChunkZ(position.z), guest.radius, x, z))
        guest.sentChunkRevisions.erase({x, z});
}

void HostReplication::beginTravel(LanPlayerRuntime& guest) {
    ++guest.chunkEpoch;
    guest.sentChunkRevisions.clear();
    guest.lodSubscriptions.clear();
    guest.lastStateSent = -1;
}

void HostReplication::visiblePlayers(DimensionId id, std::vector<Lan::PlayerView>& result) const {
    result.clear();
    for (auto [peer, guest] : std::as_const(guests).ordered()) {
        if (guest.profile.dimension == id)
            result.push_back(playerView(peer, guest.profile.identity.nickname, guest.player,
                                        guest.fishing.view(), guest.sleepFacing));
    }
}

void HostReplication::updateInterests(DimensionId id, WorldStreaming& world, std::optional<glm::ivec3> anchor) const {
    std::vector<StreamingInterest> interests;
    if (id == DimensionId::Nether && anchor)
        interests.push_back({ChunkCoordinates::worldToChunkX(anchor->x), ChunkCoordinates::worldToChunkZ(anchor->z), 2});
    for (auto [peer, guest] : std::as_const(guests).ordered()) {
        const bool pending = guest.pendingRespawn && guest.profile.netherAnchor.has_value();
        if (id == DimensionId::Nether && pending) {
            const auto p = *guest.profile.netherAnchor;
            interests.push_back({ChunkCoordinates::worldToChunkX(p.x), ChunkCoordinates::worldToChunkZ(p.z), 2});
        }
        if (guest.profile.dimension != id) continue;
        const auto position = guest.player.getPosition();
        if (!pending || id != DimensionId::Nether)
            interests.push_back({ChunkCoordinates::worldToChunkX(position.x), ChunkCoordinates::worldToChunkZ(position.z), guest.radius});
    }
    world.setAdditionalStreamingInterests(std::move(interests));
}

void HostReplication::sendSnapshots(const Frame& frame) {
    sendStates(frame);
    sendEntities(frame);
    sendChunks(frame);
}

void HostReplication::publishTransactions(DimensionId id, DimensionSimulation& runtime) {
    auto& world = runtime.world;
    std::vector<ChunkGroup> transactions;
    if (auto batch = pending.extract(id)) transactions = std::move(batch.mapped());
    if (!host.port() || (transactions.empty() && world.pistonMotions().empty())) return;

    // Each snapshot contains the final tick. Merge overlapping pushes transitively
    // so one packet cannot expose half of another push in the same chunk.
    using Key = std::pair<int, int>;
    std::vector<std::set<Key>> groups;
    std::map<Key, size_t> owners;
    for (const auto& transaction : transactions) {
        std::set<size_t> overlaps;
        for (const auto& chunk : transaction) {
            const auto found = owners.find(chunk);
            if (found != owners.end()) overlaps.insert(found->second);
        }
        size_t group = groups.size();
        if (overlaps.empty()) groups.emplace_back();
        else {
            group = *overlaps.begin();
            for (const auto candidate : overlaps)
                if (groups[candidate].size() > groups[group].size()) group = candidate;
            for (const auto previous : overlaps) {
                if (previous == group) continue;
                for (const auto& chunk : groups[previous]) owners[chunk] = group;
                groups[group].merge(groups[previous]);
            }
        }
        for (const auto& chunk : transaction) {
            groups[group].insert(chunk);
            owners[chunk] = group;
        }
    }
    std::erase_if(groups, [](const auto& group) { return group.empty(); });
    std::sort(groups.begin(), groups.end());
    if (groups.empty()) groups.emplace_back(); // Motion update without new edits.

    for (auto [peer, guest] : guests.ordered()) {
        if (guest.profile.dimension != id) continue;
        const auto transport = host.peers().find(peer);
        if (transport == host.peers().end() || !transport->second.chunks) continue;
        const auto center = guest.player.getPosition();
        for (const auto& chunks : groups) {
            Lan::BlockTransaction packet;
            packet.dimension = id;
            packet.epoch = guest.chunkEpoch;
            packet.tick = runtime.ticks + 1;
            for (const auto& motion : world.pistonMotions()) {
                const auto delta = glm::dvec3(Redstone::vector(motion.base)) - center;
                const int extent = guest.radius * 16 + 32;
                if (std::abs(delta.x) <= extent && std::abs(delta.z) <= extent)
                    packet.motions.push_back(motion);
            }
            bool complete = true;
            for (const auto& [x, z] : chunks) {
                const int64_t dx = int64_t{x} - ChunkCoordinates::worldToChunkX(center.x);
                const int64_t dz = int64_t{z} - ChunkCoordinates::worldToChunkZ(center.z);
                if (std::abs(dx) > guest.radius + 1 || std::abs(dz) > guest.radius + 1) continue;
                const auto* chunk = world.findResidentChunk(x, z);
                if (!chunk) { complete = false; break; }
                Lan::ChunkSnapshot snapshot{{id, x, z}, guest.chunkEpoch, chunk->blockRevision(), {}};
                chunk->copyRawBlocks(snapshot.blocks);
                packet.chunks.push_back(std::move(snapshot));
            }
            bool sent = complete;
            try {
                if (complete) for (auto& part : Lan::encodeBlockTransactionParts(packet, ++guest.nextBlockTransaction)) {
                    if (!host.send(peer, {Lan::MessageType::BlockTransaction, 0, std::move(part)}, true)) {
                        sent = false;
                        break;
                    }
                }
            } catch (const Lan::ProtocolError& error) {
                LOG_WARN("Circuit transaction transport: " << error.what());
                sent = false;
            }
            if (!sent) {
                host.disconnect(peer);
                break;
            }
            for (const auto& chunk : packet.chunks)
                guest.sentChunkRevisions[{chunk.address.x, chunk.address.z}] = chunk.revision;
        }
    }
}

void HostReplication::sendChunks(const Frame& frame) {
    for (auto [id, guest] : guests.ordered()) {
        const auto peer = host.peers().find(id);
        if (peer == host.peers().end() || !peer->second.chunks) continue;
        auto& runtime = frame.runtimeFor(guest.profile.dimension);
        const auto position = guest.player.getPosition();
        const int cx = ChunkCoordinates::worldToChunkX(position.x), cz = ChunkCoordinates::worldToChunkZ(position.z);
        const auto inRange = [&](int x, int z) { return inRadius(cx, cz, guest.radius, x, z); };
        for (auto it = guest.sentChunkRevisions.begin(); it != guest.sentChunkRevisions.end();) {
            if (!inRange(it->first.first, it->first.second)) it = guest.sentChunkRevisions.erase(it);
            else ++it;
        }
        std::vector<const Chunk*> available;
        for (const auto* chunk : runtime.world.getSimulationChunks())
            if (chunk->generated.load() && inRange(chunk->cx, chunk->cz)) available.push_back(chunk);
        std::sort(available.begin(), available.end(), [&](const Chunk* a, const Chunk* b) {
            const int64_t ax = static_cast<int64_t>(a->cx) - cx, az = static_cast<int64_t>(a->cz) - cz;
            const int64_t bx = static_cast<int64_t>(b->cx) - cx, bz = static_cast<int64_t>(b->cz) - cz;
            return ax * ax + az * az != bx * bx + bz * bz ? ax * ax + az * az < bx * bx + bz * bz :
                std::tie(a->cx, a->cz) < std::tie(b->cx, b->cz);
        });
        size_t sent = 0;
        for (const auto* chunk : available) {
            if (sent >= 2 || peer->second.chunks->queuedBytes() > Lan::MAX_PAYLOAD) break;
            const auto key = std::make_pair(chunk->cx, chunk->cz);
            const auto previous = guest.sentChunkRevisions.find(key);
            const uint64_t revision = chunk->blockRevision();
            if (previous != guest.sentChunkRevisions.end() && previous->second == revision) continue;
            const Lan::ChunkAddress address{guest.profile.dimension, chunk->cx, chunk->cz};
            Lan::Message message;
            const auto delta = previous == guest.sentChunkRevisions.end() ? std::nullopt :
                journal.since(address, previous->second, revision);
            if (delta && !delta->empty()) {
                message.type = Lan::MessageType::ChunkDelta;
                message.payload = Lan::encodeChunkDelta({address, guest.chunkEpoch, previous->second, revision, *delta});
            } else {
                message.type = Lan::MessageType::ChunkSnapshot;
                Lan::ChunkSnapshot snapshot{address, guest.chunkEpoch, revision, {}};
                chunk->copyRawBlocks(snapshot.blocks);
                message.payload = Lan::encodeChunkSnapshot(snapshot);
            }
            if (!host.send(id, std::move(message), true)) break;
            guest.sentChunkRevisions[key] = revision;
            ++sent;
        }
    }
}


void HostReplication::sendStates(const Frame& frame) {
    for (auto [id, guest] : guests.ordered()) {
        if (frame.now - guest.lastStateSent < .05) continue;
        auto& runtime = frame.runtimeFor(guest.profile.dimension);
        Lan::AuthorityState state;
        state.dimension = guest.profile.dimension; state.epoch = guest.chunkEpoch; state.tick = runtime.ticks;
        state.inputAcknowledged = guest.appliedInputSequence; state.phase = runtime.daylight.phase();
        state.rules = frame.rules; state.difficulty = frame.difficulty;
        state.dayDuration = frame.dayDuration; state.weather = runtime.weather.saveState();
        const auto policy = frame.timePolicies.find(static_cast<uint32_t>(guest.profile.dimension));
        if (policy != frame.timePolicies.end()) {
            state.cycleOverride = policy->second.first;
            state.advancing = policy->second.second;
        }
        state.actionCooldowns=guest.player.pluginCooldowns();
        state.dead = guest.dead; state.loading = guest.loading;
        state.sleepState = guest.sleep; state.bed = guest.bed; state.sleepFacing = guest.sleepFacing;
        state.self = playerView(id, guest.profile.identity.nickname, guest.player, guest.fishing.view(), guest.sleepFacing);
        if (frame.dimension == guest.profile.dimension)
            state.others.push_back(playerView(0, frame.nickname, frame.player, frame.fishing, frame.sleepFacing));
        for (auto [otherId, other] : guests.ordered()) {
            if (otherId == id || other.profile.dimension != guest.profile.dimension) continue;
            state.others.push_back(playerView(otherId, other.profile.identity.nickname, other.player, other.fishing.view(), other.sleepFacing));
        }
        state.miningProgress = guest.player.getMiningProgress();
        if (state.miningProgress > 0) state.miningTarget = guest.player.getHighlightedBlock();
        state.roster = guests.roster(frame.nickname, frame.dimension);
        state.window = guest.window.snapshot(guest.player, runtime);
        state.inventory = guest.player.inventory();
        state.experience=guest.player.experience();
        state.experiencePickups=guest.player.experiencePickups();state.experienceLevelSounds=guest.player.experienceLevelSounds();
        const auto& stats = guest.player.survivalStats();
        state.health = stats.health(); state.hunger = stats.hunger(); state.saturation = stats.saturation();
        state.exhaustion = stats.exhaustion(); state.foodTimer = stats.foodTickTimer();state.effects=guest.player.statusEffects().active();
        state.actionAcknowledged = guest.actionAcknowledged;
        state.inventoryRevision = state.window.revision; state.cursor = guest.window.cursor(); state.crafting = guest.window.crafting();
        if (host.send(id, {Lan::MessageType::PlayerState, 0, Lan::encodeAuthorityState(state)})) guest.lastStateSent = frame.now;
    }
}

void HostReplication::sendEntities(const Frame& frame) {
    for (auto [id, guest] : guests.ordered()) {
        if (frame.now - guest.lastEntitiesSent < .1) continue;
        const auto& runtime = frame.runtimeFor(guest.profile.dimension);
        const auto position = guest.player.getPosition();
        const int cx = ChunkCoordinates::worldToChunkX(position.x), cz = ChunkCoordinates::worldToChunkZ(position.z);
        const auto inRange = [&](glm::dvec3 p) {
            return inRadius(cx, cz, guest.radius, ChunkCoordinates::worldToChunkX(p.x), ChunkCoordinates::worldToChunkZ(p.z));
        };
        std::vector<const Entity*> visible;
        for (const auto& entity : runtime.entities.entities()) if (entity.health > 0 && inRange(entity.position)) visible.push_back(&entity);
        std::sort(visible.begin(), visible.end(), [&](const Entity* a, const Entity* b) {
            const auto da = glm::distance(a->position, position), db = glm::distance(b->position, position);
            return da == db ? a->id < b->id : da < db;
        });
        if (visible.size() > Lan::MAX_VISIBLE_ENTITIES) visible.resize(Lan::MAX_VISIBLE_ENTITIES);
        Lan::EntityBatch batch; batch.dimension = guest.profile.dimension; batch.epoch = guest.chunkEpoch; batch.tick = runtime.ticks;
        // The complete snapshot must fit one protocol frame. Reserve room for
        // deaths/headers and retain nearest entities when plugin JSON is large.
        size_t entityBytes=Lan::MAX_PAYLOAD-64*1024;
        for (const auto* entity : visible) {
            const size_t cost=524+Plugins::entityKey(static_cast<uint16_t>(entity->type)).size()+entity->pluginState.size();
            if(cost>entityBytes)break;
            entityBytes-=cost;
            EntitySnapshot snapshot;
            snapshot.id = entity->id; snapshot.type = entity->type; snapshot.position = entity->position;
            snapshot.velocity = entity->velocity; snapshot.locomotion = entity->locomotionVelocity; snapshot.facing = entity->facing;
            snapshot.health = entity->health; snapshot.age = entity->ageSeconds; snapshot.hurt = entity->hurtFlashSeconds; snapshot.burning = entity->burningSeconds;
            snapshot.pluginState=entity->pluginState;snapshot.pluginStateVersion=entity->pluginStateVersion;
            snapshot.item = entity->item; snapshot.seed = entity->behaviorSeed; snapshot.inGround = entity->inGround;
            snapshot.playerOwned = entity->playerOwned; snapshot.sleeping = entity->sleeping; snapshot.attacking = entity->attackPending;
            snapshot.nether=entity->nether;snapshot.effects=entity->effects.active();snapshot.riderId=entity->riderId;snapshot.experienceOrb=entity->experienceOrb;
            snapshot.visual=entity->visual;
            snapshot.villager = entity->villager; batch.entities.push_back(std::move(snapshot));
        }
        for (const auto& dead : runtime.entities.deadEntityRenders()) if (inRange(dead.position) && batch.deaths.size() < Lan::MAX_VISIBLE_DEATHS)
            batch.deaths.push_back({dead.id, dead.type, dead.position, dead.velocity, dead.facing, dead.behaviorSeed, dead.elapsed, dead.scale, dead.appearance});
        if (host.send(id, {Lan::MessageType::EntityState, 0, Lan::encodeEntityBatch(batch)})) guest.lastEntitiesSent = frame.now;
    }
}
