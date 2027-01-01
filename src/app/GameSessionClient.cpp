#include "network/EntityProtocol.h"
#include "world/WorldRuntime.h"
#include "world/ChunkCoordinates.h"
#include "app/GameSession.h"
#include "network/SkinProtocol.h"
#include "network/LodProtocol.h"
#include "network/PistonProtocol.h"
#include "network/EntityProtocol.h"
#include "debug/Log.h"
#include "plugins/ContentQueries.h"
#include "renderer/GameRenderer.h"
#include "world/WorldGenContext.h"
#include <algorithm>
#include <cmath>

bool GameSession::joinLanRoom(const std::string& address, uint16_t port, double now) {
    lanFailure.clear();
    if (hasWorldStore() || hostingLan()) { lanFailure = "Leave the current world before joining"; return false; }
    closeReplica();
    try {
        const auto identity = Lan::ProfileStore::localIdentity(dataDirectory);
        if (!lanClient.join(address, port, lanCompatibility(), identity, now)) {
            lanFailure = lanClient.error(); return false;
        }
        replicaLodRoot = dataDirectory / "lan-cache" / Lan::randomToken();
        lanJoining = true; lanNow = now;
        loadingNewWorld = false; terrainGenerated = false; loadingGenerationComplete = false;
        worldLoadingStarted = RuntimeClock{}.now();
        return true;
    } catch (const std::exception& error) { lanFailure = error.what(); return false; }
}

void GameSession::closeReplica() {
    if (!replicaLodRoot.empty()) {
        threadPool.waitIdle();
        for (auto [id, runtime] : dimensions.ordered()) runtime.world.presentation.setReplicaLodCache({});
        std::error_code error;
        std::filesystem::remove_all(replicaLodRoot, error);
        if (error) LOG_WARN("Could not remove transient LAN LOD cache: " << error.message());
        replicaLodRoot.clear();
    }
    player.setRoomPlayerId(0);player.clearPluginCooldowns();
    roomSkins.clear(); skinSubmitted=false;
    lanClient.close(); lanJoining = false; replicaWorldInfo = replicaOwnerState = false;
    replica.reset();
    for (auto [id, runtime] : dimensions.ordered()) runtime.world.presentation.clearReplicaLod();
    replicaInput = {}; replicaLastInputSent = -1;
    presentation.clearEvents();
    replicaRoster.clear(); replicaOthers.clear(); replicaFishing = {}; chat.reset();
    replicaDeathNotified = replicaSleepStarted = replicaSleepEnded = false; replicaWindow = {};
}

void GameSession::sendReplicaInput(bool force) {
    if (!lanJoining || !lanWorldReady() || lanClient.state() != Lan::Client::State::Connected ||
        (!force && lanNow - replicaLastInputSent < 1.0 / 30.0)) return;
    replicaInput.dimension = dimension;
    replicaInput.yaw = std::remainder(player.getYaw(), 360.0f); replicaInput.pitch = player.getPitch();
    replicaInput.selected = static_cast<uint8_t>(player.selectedSlot());
    replicaInput.lodRadius = static_cast<uint16_t>(dimensions.lod().enabled ? dimensions.lod().distanceChunks : 0);
    replicaInput.radius = static_cast<uint8_t>(std::clamp(Config::RENDER_DISTANCE, 2, 16));
    if (!player.isMouseLocked() || playerDead || isSleeping()) {
        replicaInput.forward = replicaInput.strafe = 0; replicaInput.buttons = 0;
    }
    if (lanClient.send({Lan::MessageType::Input, 0, Lan::encodePlayerInput(replicaInput)})) replicaLastInputSent = lanNow;
}

void GameSession::applyReplicaState(const Lan::AuthorityState& state) {
    if (!replicaWorldInfo || state.self.id != lanClient.peerId()) throw Lan::ProtocolError("Invalid authority recipient");
    if (state.epoch < replica.epoch()) return;
    const bool initial = !replicaOwnerState || state.epoch != replica.epoch();
    if (!initial && state.dimension != dimension) throw Lan::ProtocolError("Dimension changed without stream epoch");
    if (initial) {
        dimension = state.dimension;
        ensureDimension(dimension);
        world().setReplicaMode(true); entities().setNaturalSpawningEnabled(false);
        player.bindWorld(world(), &entities()); player.setAuthority(false);player.setRoomPlayerId(lanClient.peerId());
        updateLanInterests();
        replica.begin(state.epoch);
        world().presentation.clearReplicaLod();
        resetTransientState(false, state.tick, RuntimeClock{}.now());
        loadingReason = dimension != DimensionId::Overworld ? LoadingReason::Dimension : LoadingReason::World;
        player.setOrientation(state.self.yaw, state.self.pitch);
    }
    if (state.tick < simulation().ticks) throw Lan::ProtocolError("Authority clock moved backwards");
    simulation().ticks = state.tick; simulation().daylight.setPhase(state.phase);
    simulation().weather.reset(metadata().seed, state.weather);
    persistence.updateReplica(dimension, state.dayDuration, state.rules, state.difficulty);
    persistence.setTimePolicy(static_cast<uint32_t>(dimension), state.cycleOverride, state.advancing);
    player.setPluginCooldowns(state.actionCooldowns);
    for (auto [id, runtime] : dimensions.ordered()) runtime.world.ticks.setGameRules(state.rules);
    if (player.gameMode() != state.self.mode || player.difficulty() != state.difficulty || initial) player.configureRules(state.self.mode, state.difficulty);
    player.reconcileReplica(state.self.position, state.self.visual.velocity, state.self.visual.grounded,
                            state.self.flying, state.self.visual.pose, initial);
    player.inventory() = state.inventory;
    player.applyReplicaVisualState(state.self.visual);
    player.setReplicaMining(state.miningProgress, state.miningTarget);
    player.survivalStats().set(state.health, state.hunger, state.saturation, state.exhaustion, state.foodTimer);
    player.statusEffects().restore(state.effects);
    player.experience()=state.experience;
    presentation.observeExperience(state.experiencePickups, state.experienceLevelSounds, initial);
    playerDead = state.dead;
    if (sleepState == SleepVisualState::Awake && state.sleepState != 0) replicaSleepStarted = true;
    if (sleepState != SleepVisualState::Awake && state.sleepState == 0) replicaSleepEnded = true;
    sleepState = static_cast<SleepVisualState>(state.sleepState); sleepBed = state.bed;
    sleepProgress = state.self.visual.sleepProgress; sleepFacingDirection = state.sleepFacing;
    player.setSleepingVisual(state.self.visual.sleeping, state.self.visual.sleepProgress);
    replicaOthers = state.others; replicaRoster = state.roster; replicaFishing = state.self.fishing;
    replicaWindow = state.window; replicaWindow.revision = state.inventoryRevision;
    replicaWindow.cursor = state.cursor; replicaWindow.crafting = state.crafting;
    if (replica.acknowledge(state.actionAcknowledged) || initial)
        player.setSelectedSlot(state.self.selected);
    replicaOwnerState = true;
    sendReplicaAction();
}

namespace {
void applyTerrain(WorldReplication& replication, WorldPresentation& presentation, ReplicaStream& stream, const ReplicaStream::Range& range) {
    for (int count = 0; count < 2; ++count) {
        auto message = stream.take();
        if (!message) break;
        if (message->type == Lan::MessageType::LodColumns) {
            const auto update = Lan::decodeLodUpdate(message->payload, true);
            if (update.dimension != range.dimension) continue;
            stream.lod().receive(update.key, update.revision, [&] {
                presentation.applyReplicaLod(update.key, update.revision, update.columns);
            });
        } else if (message->type == Lan::MessageType::BlockTransaction) {
            auto transaction = stream.assemble(message->payload);
            if (!transaction || transaction->dimension != range.dimension) continue;
            std::vector<WorldReplication::ReplicaColumn> columns;
            columns.reserve(transaction->chunks.size());
            for (const auto& chunk : transaction->chunks)
                columns.push_back({chunk.address.x, chunk.address.z, chunk.blocks});
            if (!replication.installReplicaBatch(transaction->tick, columns, std::move(transaction->motions)))
                throw Lan::ProtocolError("Invalid transaction snapshot");
            for (const auto& chunk : transaction->chunks)
                stream.installed(chunk.address, chunk.revision);
        } else if (message->type == Lan::MessageType::ChunkSnapshot) {
            const auto snapshot = Lan::decodeChunkSnapshot(message->payload);
            if (!range.contains(snapshot.address) || stream.revision(snapshot.address) >= snapshot.revision) continue;
            if (replication.installReplicaSnapshot(snapshot.address.x, snapshot.address.z, snapshot.blocks))
                stream.installed(snapshot.address, snapshot.revision);
            else stream.invalidate(snapshot.address);
        } else {
            const auto delta = Lan::decodeChunkDelta(message->payload);
            if (!range.contains(delta.address)) continue;
            const auto previous = stream.revision(delta.address);
            if (previous >= delta.revision) continue;
            if (previous == delta.base) {
                std::vector<std::pair<uint32_t, BlockId>> edits;
                for (const auto& edit : delta.edits) edits.emplace_back(edit.index, static_cast<BlockId>(edit.block));
                if (replication.installReplicaEdits(delta.address.x, delta.address.z, edits)) {
                    stream.installed(delta.address, delta.revision);
                    continue;
                }
            }
            stream.invalidate(delta.address);
        }
    }
    stream.retain(range);
}
}

void GameSession::pollReplica(double now) {
    lanNow = now;
    try {
        for (auto& received : lanClient.poll(now)) {
            auto& message = received.message;
            if (received.chunks) {
                replica.enqueue(std::move(message));
            } else if (message.type == Lan::MessageType::Environment) {
                if (replicaWorldInfo) throw Lan::ProtocolError("Duplicate world description");
                const auto info = Lan::decodeWorldInfo(message.payload);
                if (info.generationVersion != WorldGenContext::GENERATION_VERSION) throw Lan::ProtocolError("Incompatible world generation");
                WorldMetadata description;
                description.displayName = info.name;
                description.seed = info.seed;
                description.generationVersion = info.generationVersion;
                description.worldType = info.type;
                description.generation = info.generation;
                description.difficulty = info.difficulty;
                description.gameRules = info.rules;
                persistence.beginReplica(std::move(description));
                replicaWorldInfo = true;
            } else if(message.type==Lan::MessageType::Skin) {
                const auto update=Lan::readSkin(message.payload);
                if(!replicaWorldInfo || update.id==lanClient.peerId())
                    throw Lan::ProtocolError("Unexpected skin owner");
                if(!update.skin) roomSkins.erase(update.id);
                else if(roomSkins.size()>=Lan::MAX_PLAYERS-1 ||
                        !roomSkins.emplace(update.id,*update.skin).second)
                    throw Lan::ProtocolError("Invalid room skin count");
            } else if (message.type == Lan::MessageType::PlayerState) applyReplicaState(Lan::decodeAuthorityState(message.payload));
            else if (message.type == Lan::MessageType::Chat) chat.receiveHost(message.payload);
            else if (message.type == Lan::MessageType::Event) {
                auto event = Lan::decodeGameEvent(message.payload);
                if (event.dimension == dimension && event.epoch == replica.epoch()) presentation.enqueue(event);
            }
            else if(message.type==Lan::MessageType::PluginParticle){
                Lan::Reader reader(message.payload);const auto dim=Lan::readDimension(reader);const auto epoch=reader.u64();const auto key=reader.text();MC_ParticleEmission e{};e.size=sizeof(e);e.dimension=static_cast<uint32_t>(dim);e.local_only=1;e.particle=key.c_str();e.count=reader.u32();for(double& v:e.position){v=reader.f64();if(!std::isfinite(v)||std::abs(v)>30000000)throw Lan::ProtocolError("Invalid particle position");}reader.finish();if(!e.count||e.count>128)throw Lan::ProtocolError("Invalid particle count");if(dim==dimension&&epoch==replica.epoch()&&Plugins::content().extensions.particles.count(key))presentation.emitPlugin(e);
            }
            else if (message.type == Lan::MessageType::LodInvalidate) {
                const auto update = Lan::decodeLodUpdate(message.payload, false);
                if (update.epoch == replica.epoch() && update.dimension == dimension) {
                    replica.lod().invalidate(update.key, update.revision);
                }
            }
            else if (message.type == Lan::MessageType::EntityState) {
                const auto batch = Lan::decodeEntityBatch(message.payload);
                if (!lanWorldReady()) throw Lan::ProtocolError("Entity state before bootstrap");
                // Ordered updates can share a tick (e.g. spawn then trade).
                // Action sequences independently suppress duplicate playback.
                if (batch.dimension == dimension && replica.acceptEntities(batch.epoch, batch.tick)) {
                    entities().applyReplicaSnapshots(batch.entities, batch.deaths);
                }
            } else throw Lan::ProtocolError("Unexpected host control message");
        }
        if (lanClient.state() == Lan::Client::State::Failed) { lanFailure = lanClient.error(); return; }
        if(replicaWorldInfo && !skinSubmitted && lanClient.state()==Lan::Client::State::Connected) {
            if(!lanClient.send(Lan::skinMessage(0,&localSkin))) throw Lan::ProtocolError("Skin upload failed");
            skinSubmitted=true;
        }
        if (!lanWorldReady()) return;
        world().streaming.update(player.getPosition());
        const int cx = ChunkCoordinates::worldToChunkX(player.getPosition().x), cz = ChunkCoordinates::worldToChunkZ(player.getPosition().z);
        const int radius = std::clamp(Config::RENDER_DISTANCE, 2, 16);
        const ReplicaStream::Range range{dimension, cx, cz, radius};
        applyTerrain(world().replication, world().presentation, replica, range);
        size_t requested = 0;
        for (const auto* chunk : world().getActiveChunks()) {
            Lan::ChunkAddress address{dimension, chunk->cx, chunk->cz};
            if (!range.contains(address) || !replica.needsRequest(address)) continue;
            if (requested++ >= 2) break;
            Lan::Writer writer; writer.u8(1); Lan::writeDimension(writer,dimension); writer.u64(replica.epoch());
            writer.u32(static_cast<uint32_t>(chunk->cx)); writer.u32(static_cast<uint32_t>(chunk->cz));
            if (lanClient.send({Lan::MessageType::ChunkRequest, 0, std::move(writer.bytes)})) replica.requested(address);
        }
        sendReplicaInput();
        pollReplicaLod();
    } catch (const std::exception& error) {
        lanFailure = error.what(); lanClient.close();
        LOG_ERROR("LAN replica disconnected: " << error.what());
    }
}

void GameSession::updateReplica(float dt, IGameRenderer* renderer, const Feedback& feedback) {
    if (!lanWorldReady() || lanConnectionFailed()) return;
    presentation.presentEvents(dimension, player.getPosition(), feedback, lanClient.peerId(), replica.epoch());
    presentation.presentExperience(feedback);
    if (feedback.setRainVolume) feedback.setRainVolume(weather().rainGradient() * .72f);
    if (replicaSleepStarted) { replicaSleepStarted = false; if (feedback.sleepStarted) feedback.sleepStarted(); }
    if (replicaSleepEnded) { replicaSleepEnded = false; if (feedback.sleepEnded) feedback.sleepEnded(); }
    if (playerDead && !replicaDeathNotified) {
        replicaDeathNotified = true;
        if (feedback.playerDied) feedback.playerDied();
        if (feedback.playerDeathMessage) feedback.playerDeathMessage();
    }
    if (!playerDead) { replicaDeathNotified = false; player.update(dt); }
    world().streaming.update(player.getPosition(), 0, glm::dvec3(player.velocity()));
    world().streaming.processCompletedGenerations(); world().presentation.enqueueMeshBuilds();
    world().presentation.processCompletedMeshes(renderer, Config::MESH_UPLOADS_PER_FRAME);
    world().presentation.updateLod(player.getPosition()); world().presentation.processCompletedLod(renderer);
    entities().advanceReplicaPresentation(dt);
    presentation.update(simulation(), player.getPosition(), dt, metadata().seed);
}
