#include "plugins/Runtime.h"
#include "app/GameSession.h"
#include <utility>
#include "game/SaveStore.h"
#include "debug/Log.h"
#include "game/SurvivalSession.h"
#include "plugins/ContentQueries.h"
#include "world/WorldGenContext.h"
#include <algorithm>
#include <cmath>

Lan::Compatibility GameSession::lanCompatibility() {
    const auto& description=Plugins::content().networkDescription;
    return {Config::GAME_VERSION, WorldGenContext::GENERATION_VERSION, Lan::contentSignature(description), description};
}

bool GameSession::openLanRoom(uint16_t port, size_t capacity, bool loopbackOnly) {
    if (hostingLan()) return true;
    lanFailure.clear();
    if (!saveStore || !terrainGenerated) {
        lanFailure = "World is not ready";
        return false;
    }
    try {
        hostIdentity = Lan::ProfileStore::localIdentity(dataDirectory);
        guests.open(saveStore->worldDirectory() / "players");
        lanHost.admit = [this](const Lan::Identity& identity) {
            return identity.id != hostIdentity.id && guests.accepts(identity);
        };
        if (!lanHost.open(port, lanCompatibility(), capacity, loopbackOnly)) {
            lanFailure = lanHost.error();
            guests.clear();
            return false;
        }
        forEachDimension([this](DimensionId id, DimensionSimulation& runtime) {
            replication.observe(runtime.world, id);
        });
        return true;
    } catch (const std::exception& error) {
        lanFailure = error.what();
        lanHost.close();
        guests.clear();
        return false;
    }
}

void GameSession::admitLanPlayer(uint64_t id) {
    const auto peer = lanHost.peers().find(id);
    if (peer == lanHost.peers().end()) return;
    auto profile = guests.load(peer->second.identity, metadata().gameMode, metadata().worldSpawn);
    auto& runtime = ensureDimension(profile.dimension);
    if(Plugins::dimensionContent(profile.dimension).sampleSpawn) {
        const auto target=static_cast<uint32_t>(profile.dimension);
        const auto landing=dimensionLanding(profile.dimension,profile.positioned[target]?
            std::optional<glm::dvec3>(profile.positions[target]):std::nullopt);
        if(!landing)throw std::runtime_error("Dimension has no safe landing");
        profile.positions[target]=*landing;profile.positioned[target]=true;
    }
    auto guest = services.guest?services.guest(runtime.world,runtime.entities,std::move(profile)):
        std::make_unique<LanPlayerRuntime>(runtime.world,runtime.entities,std::move(profile));
    if(!guest)throw std::runtime_error("Remote player factory returned no runtime");
    guest->player.setBedCallback([this, id](const glm::ivec3& bed) { (void)beginLanSleep(id, bed); });
    auto& admitted = guests.admit(id, std::move(guest), metadata().difficulty);
    auto event = admitted.player.pluginEvent(MC_PLAYER_JOIN);
    event.role = MC_HOST;
    Plugins::dispatch(event);
    bindLanFeedback(admitted.player, id);
    Lan::WorldInfo info{metadata().displayName, metadata().seed, metadata().generationVersion,
                        metadata().worldType, metadata().difficulty, metadata().gameRules,metadata().generation};
    if (!lanHost.send(id, {Lan::MessageType::Environment, 0, Lan::encodeWorldInfo(info)}))
        lanHost.disconnect(id);
    else broadcastLanChat({Lan::ChatKind::Joined, peer->second.identity.nickname, {}});
}

void GameSession::saveLanPlayer(LanPlayerRuntime& guest) {
    if(!Plugins::runtimeFault().empty())return;
    guests.save(guest, ensureDimension(guest.profile.dimension), metadata().worldSpawn);
}

void GameSession::saveLanPlayers() {
    if (!Plugins::runtimeFault().empty()) return;
    for (auto [peer, guest] : guests.ordered()) saveLanPlayer(guest);
}

std::vector<std::pair<std::string, Player*>> GameSession::commandTargets(const std::string& selector) {
    std::vector<std::pair<std::string, Player*>> targets;
    const auto hostName = hostIdentity.nickname.empty() ? "Player" : hostIdentity.nickname;
    if (selector == "@s" || selector == "@a" || selector == hostName) targets.emplace_back(hostName, &player);
    guests.appendTargets(selector, targets);
    return targets;
}

std::vector<EntityPlayerView> GameSession::occupants(DimensionId id) {
    std::vector<EntityPlayerView> result;
    if (dimension == id) result.push_back({0, &player, !playerDead, !playerDead, terrainGenerated});
    for (auto [peer, guest] : guests.ordered())
        if (guest.profile.dimension == id)
            result.push_back({peer, &guest.player, !guest.dead, !guest.dead, !guest.loading});
    return result;
}

void GameSession::removeLanPlayer(uint64_t id) {
    const auto found = guests.find(id);
    if (!found) return;
    auto& guest = *found;
    {auto e=guest.player.pluginEvent(MC_PLAYER_LEAVE);e.role=MC_HOST;Plugins::dispatch(e);}
    guest.fishing.cancel();
    auto& runtime = simulation(guest.profile.dimension);
    for (const auto& stack : guest.window.close(guest.player.inventory()))
        runtime.entities.spawnItem(guest.player.getPosition() + glm::dvec3(0, .5, 0), stack);
    try { saveLanPlayer(guest); }
    catch (const std::exception& error) {
        lanFailure = error.what();
        LOG_ERROR("Could not save LAN player: " << error.what());
    }
    const auto nickname = guest.profile.identity.nickname;
    runtime.entities.dismount(id);portalStates.erase(id);
    guests.remove(id);
    if (hostingLan()) broadcastLanChat({Lan::ChatKind::Left, nickname, {}});
}

void GameSession::closeLanRoom() {
    if (hostingLan() && canCheckpoint()) {
        captureSave();
        checkpoints.finish();
    }
    if (hostingLan()) closeAuthorityWindow(player, simulation(), hostWindow, hostWindowView);
    lodJobs.clear();
    lanHost.close(Plugins::runtimeFault());
    hostEvents.clear();
    forEachDimension([](DimensionId, DimensionSimulation& runtime) {
        runtime.world.setBlockMutationCallback({});
    });
    replication.clear();
    while (const auto id = guests.nextAfter(0)) removeLanPlayer(id);
    guests.clear();
    lanEvents.clear();
    lanChat.clear(); hostChatTokens = 5; hostChatLast = lanNow;
    updateLanInterests();
}

void GameSession::pollLan(double now) {
    if (lanJoining) { pollReplica(now); return; }
    if (!hostingLan()) return;
    lanNow = now;
    const auto batch = hostEvents.collect(lanHost.poll(now), tickInProgress(),
        [this](uint64_t id) { return lanHost.peers().contains(id); },
        [this](uint64_t id) { return guests.contains(id); });
    for (auto peer : batch.overflow) lanHost.disconnect(peer);
    if (!batch.ready) return;
    const auto& events = *batch.ready;
    for (uint64_t id : events.left) removeLanPlayer(id);
    for (uint64_t id : events.joined) {
        try { admitLanPlayer(id); }
        catch (const std::exception& error) {
            lanFailure = error.what();
            LOG_ERROR("LAN admission failed: " << error.what());
            lanHost.disconnect(id);
        }
    }
    for (const auto& received : events.messages) {
        const auto found = guests.find(received.peer);
        if (!found) continue;
        auto& guest = *found;
        try {
            if (received.chunks) throw Lan::ProtocolError("Unexpected client bulk message");
            if (received.message.type == Lan::MessageType::Leave && received.message.payload.empty()) {
                lanHost.disconnect(received.peer);
                removeLanPlayer(received.peer);
                continue;
            }
            if (received.message.type == Lan::MessageType::ChunkRequest) {
                HostReplication::requestChunk(guest, received.message.payload);
                continue;
            }
            if (received.message.type == Lan::MessageType::LodRequest) {
                requestLanLod(guest, Lan::decodeLodUpdate(received.message.payload, false)); continue;
            }
            if (received.message.type == Lan::MessageType::Chat) {
                auto message = Lan::decodeChat(received.message.payload);
                if (message.kind != Lan::ChatKind::Message || !message.nickname.empty()) throw Lan::ProtocolError("Invalid guest chat sender");
                guest.chatTokens = std::min(5.0f, guest.chatTokens + static_cast<float>(std::max(0.0, now - guest.chatLast)));
                guest.chatLast = now;
                if (guest.chatTokens >= 1) {
                    guest.chatTokens -= 1;
                    message.nickname = guest.profile.identity.nickname;
                    broadcastLanChat(message);
                }
                continue;
            }
            if (received.message.type == Lan::MessageType::Action) {
                applyLanAction(guest, Lan::decodeGameAction(received.message.payload));
                continue;
            }
            if (received.message.type != Lan::MessageType::Input)
                throw Lan::ProtocolError("Unexpected client message");
            const auto input = Lan::decodePlayerInput(received.message.payload);
            if (input.dimension != guest.profile.dimension) continue;
            // Preserve transitions when multiple packets arrive before a tick.
            if (guest.pendingInputs.size()>=Lan::MAX_QUEUED_BYTES/sizeof(Lan::PlayerInput))
                throw Lan::ProtocolError("Excessive pending player input");
            guest.pendingInputs.push_back(input);
            guest.radius = input.radius; guest.lodRadius = input.lodRadius;
            // Actions are applied on the simulation tick after terrain readiness
            // validation. TCP packet count never controls elapsed game time.
            guest.inputSequence = received.message.sequence;
        } catch (const Lan::ProtocolError& error) {
            LOG_WARN("Rejected LAN gameplay packet: " << error.what());
            lanHost.disconnect(received.peer);
            removeLanPlayer(received.peer);
        }
    }
    updateLanInterests();
    sendLanSnapshots();
    sendLanLod();
}

void GameSession::sendLanSnapshots() {
    if (tickInProgress()) return;
    replication.sendSnapshots({lanNow, dimension, hostIdentity.nickname, player, fishing.view(),
        sleepFacingDirection, metadata().gameRules, metadata().difficulty,
        metadata().dayNightDurationSeconds, metadata().timePolicies,
        [this](DimensionId id) -> DimensionSimulation& { return simulation(id); },
        [this](LanPlayerRuntime& guest, DimensionSimulation& runtime) {
            return authorityWindow(guest.player, runtime, guest.window, guest.windowView);
        }});
}

void GameSession::updateLanInterests() {
    if (!lanJoining) replication.visiblePlayers(dimension, replicaOthers);
    std::optional<glm::ivec3> anchor;
    if (pendingRespawn) {
        const auto found = metadata().dimensions.find(static_cast<uint32_t>(DimensionId::Nether));
        if (found != metadata().dimensions.end()) anchor = found->second.anchorSpawn;
    }
    forEachDimension([&](DimensionId id, DimensionSimulation& runtime) {
        runtime.entities.setPvpPlayers(hostingLan() && lanPvp, occupants(id));
        runtime.world.setLocalRenderEnabled(id == dimension);
        replication.updateInterests(id, runtime.world, anchor);
    });
}

void GameSession::updateLanPlayers(float dt) {
    static const std::array<InputBinding, INPUT_ACTION_COUNT> noPhysicalBindings{};
    for (auto [id, guest] : guests.ordered()) {
        const Plugins::ActorScope actor({id,static_cast<uint32_t>(guest.profile.dimension),MC_HOST});
        auto& runtime = simulation(guest.profile.dimension);
        if(runtime.world.redstoneTickPending())continue;
        const auto position = guest.player.getPosition();
        const int cx = World::worldToChunkX(position.x), cz = World::worldToChunkZ(position.z);
        bool ready = true;
        for (int dx = -1; dx <= 1; ++dx) for (int dz = -1; dz <= 1; ++dz)
            if(dx*dx+dz*dz<=guest.radius*guest.radius)
                ready = ready && runtime.world.isGeneratedAt((cx + dx) * 16, (cz + dz) * 16);
        guest.loading = !ready;
        if(guest.player.onGround())guest.profile.safePositions[static_cast<uint32_t>(guest.profile.dimension)]=guest.player.getPosition();
        const auto& definition=Plugins::dimensionContent(guest.profile.dimension);
        if(!definition.voidTarget.empty()&&guest.player.getPosition().y<Config::WORLD_MIN_Y-2) {
            const auto target=static_cast<DimensionId>(Plugins::resolveDimension(definition.voidTarget));
            const auto targetId=static_cast<uint32_t>(target);auto safe=guest.profile.safePositions.find(targetId);
            if(safe!=guest.profile.safePositions.end()){guest.profile.positions[targetId]=safe->second;guest.profile.positioned[targetId]=true;}
            if(travelLanPlayer(guest,target))continue;
        }
        auto inputs=std::exchange(guest.pendingInputs,{});
        if (!inputs.empty()) guest.idleInputTicks=0;
        else if (guest.idleInputTicks<21) ++guest.idleInputTicks;
        const bool blocked=guest.dead || guest.loading ||
            guest.windowView.kind!=InventoryWindowKind::Closed || guest.sleep!=0 ||
            guest.idleInputTicks>20;
        if(blocked) {
            guest.input.clearVirtual();
            guest.input.update(noPhysicalBindings);
            inputs.clear();
            if (guest.dead || guest.loading) guest.player.cancelBowCharge();
            if(guest.appliedButtons & Lan::InputButtons::Attack)
                guest.player.handleMouseButton(MouseButton::Left,ButtonAction::Release);
            if(guest.appliedButtons & Lan::InputButtons::Use)
                guest.player.handleMouseButton(MouseButton::Right,ButtonAction::Release);
            guest.buttons=0;
        }
        for(const auto& input:inputs) {
            guest.input.clearVirtual();
            guest.input.setVirtual(InputAction::MoveForward, std::max(0.0f, input.forward));
            guest.input.setVirtual(InputAction::MoveBackward, std::max(0.0f, -input.forward));
            guest.input.setVirtual(InputAction::MoveRight, std::max(0.0f, input.strafe));
            guest.input.setVirtual(InputAction::MoveLeft, std::max(0.0f, -input.strafe));
            guest.input.setVirtual(InputAction::Jump, (input.buttons & Lan::InputButtons::Jump) ? 1 : 0);
            guest.input.setVirtual(InputAction::Sneak, (input.buttons & Lan::InputButtons::Sneak) ? 1 : 0);
            guest.input.setVirtual(InputAction::Sprint, (input.buttons & Lan::InputButtons::Sprint) ? 1 : 0);
            guest.input.update(noPhysicalBindings);
        }
        if (!inputs.empty()) {
            const auto& last=inputs.back();
            guest.player.setOrientation(last.yaw,last.pitch);
            guest.buttons=last.buttons;
        }
        guest.player.setMouseLocked(!guest.dead && !guest.loading && guest.sleep == 0 && guest.windowView.kind == InventoryWindowKind::Closed);
        if (!guest.dead && !guest.loading) {
            guest.player.handleMovement(guest.input, dt);
            FishingEnvironment environment{
                [&runtime](glm::ivec3 p) { return runtime.world.getLoadedBlock(p.x, p.y, p.z); },
                [&runtime](glm::ivec3 p) { return runtime.world.hasSkyAccess(p.x, p.y, p.z); },
                [&runtime](glm::ivec3 p) { return runtime.weather.raining() &&
                    runtime.world.precipitationAt(p.x, p.y, p.z) == PrecipitationType::Rain; }
            };
            for (const auto& input:inputs) {
                guest.player.setOrientation(input.yaw,input.pitch);
                guest.player.setSelectedSlot(input.selected);
                const auto item = guest.player.activeItem();
                if (guest.fishing.view().active() && (guest.player.selectedSlot() != guest.fishingSlot ||
                    item.id != ItemId::FISHING_ROD || item.damage != guest.fishingRodDamage)) guest.fishing.cancel();
                for (const auto& binding : std::array<std::pair<uint8_t, int>, 2>{{
                        {Lan::InputButtons::Attack, MouseButton::Left}, {Lan::InputButtons::Use, MouseButton::Right}}}) {
                    if (!((input.buttons^guest.appliedButtons)&binding.first)) continue;
                    if (!(input.buttons & binding.first)) {
                        guest.player.handleMouseButton(binding.second,ButtonAction::Release);
                        continue;
                    }
                    auto useEvent=guest.player.pluginEvent(MC_USE_PRE);
                    const bool use=binding.second==MouseButton::Right&&!guest.player.isSpectator();
                    if(use) {
                        useEvent.item=static_cast<uint16_t>(guest.player.activeItem().id);
                        const auto hit=runtime.world.raycast(guest.player.getEyePosition(),guest.player.getForward(),Config::REACH_DISTANCE);
                        if(hit){useEvent.x=hit->blockPos.x;useEvent.y=hit->blockPos.y;useEvent.z=hit->blockPos.z;useEvent.block=static_cast<uint16_t>(runtime.world.getBlock(useEvent.x,useEvent.y,useEvent.z));}
                        if(!Plugins::dispatch(useEvent))continue;
                    }
                    if (binding.second == MouseButton::Right && item.id == ItemId::FISHING_ROD) {
                        guest.fishing.update(0, guest.player.getEyePosition(), environment);
                        guest.fishingSlot = guest.player.selectedSlot();
                        guest.fishingRodDamage = item.damage;
                        guest.fishing.setEnchantments(item.enchantment(EnchantmentId::LuckOfTheSea), item.enchantment(EnchantmentId::Lure));
                        guest.fishing.use(guest.player.getEyePosition(), guest.player.getForward(), guest.player.velocity(), environment);
                        guest.player.animateItemUse();
                    } else guest.player.handleMouseButton(binding.second, ButtonAction::Press);
                    if(use){useEvent.kind=MC_USE_POST;useEvent.cancelled=0;Plugins::dispatch(useEvent);}
                }
                guest.appliedButtons=input.buttons;
            }
            const auto held=guest.player.activeItem();
            if (guest.fishing.view().active() && (guest.player.selectedSlot()!=guest.fishingSlot ||
                held.id!=ItemId::FISHING_ROD || held.damage!=guest.fishingRodDamage)) guest.fishing.cancel();
            const auto eye = guest.player.getEyePosition();
            const glm::ivec3 eyeBlock(glm::floor(eye));
            guest.player.setRainExposure(runtime.weather.raining() &&
                runtime.world.precipitationAt(eyeBlock.x, eyeBlock.y, eyeBlock.z) == PrecipitationType::Rain &&
                runtime.world.hasSkyAccess(eyeBlock.x, eyeBlock.y, eyeBlock.z));
            guest.player.update(dt);
            guest.fishing.update(dt, guest.player.getEyePosition(), environment);
            for (const auto& event : guest.fishing.takeEvents()) {
                Lan::GameEvent remote; remote.kind = Lan::EventKind::Fishing; remote.owner = id; remote.dimension = guest.profile.dimension; remote.position = event.position; remote.flags = static_cast<uint8_t>(event.kind);
                broadcastGameEvent(remote, false, true);
                if (!event.catchItem.empty()) {
                    runtime.entities.spawnExperience(guest.player.getPosition()+glm::dvec3(0,.5,0),event.experience);
                    const auto delta = guest.player.getPosition() + glm::dvec3(0, .7, 0) - event.position;
                    const float duration = std::clamp(static_cast<float>(glm::length(delta)) / 12, .2f, 1.2f);
                    runtime.entities.spawnItem(event.position, event.catchItem,
                        glm::vec3(delta / static_cast<double>(duration)) + glm::vec3(0, 10 * duration, 0), .15f);
                }
                if (event.wear && guest.player.isSurvival() && guest.fishingSlot >= 0) {
                    auto& rod = guest.player.inventory().slot(static_cast<size_t>(guest.fishingSlot));
                    if (rod.id == ItemId::FISHING_ROD) {
                        EquipmentRules::damage(rod,event.wear,guest.player.m_equipmentRandom);
                        guest.fishingRodDamage = rod.damage;
                    }
                }
            }
        }
        guest.appliedButtons = guest.buttons;
        guest.appliedInputSequence = guest.inputSequence;
        guest.input.beginFrame();
    }
}

std::string GameSession::lanNickname() const {
    try { return Lan::ProfileStore::localIdentity(dataDirectory).nickname; }
    catch (const std::exception& error) { LOG_ERROR(error.what()); return "Player"; }
}
bool GameSession::setLanNickname(const std::string& nickname) {
    try {
        if (!Lan::ProfileStore::setLocalNickname(dataDirectory, nickname)) return false;
        if (hostingLan()) hostIdentity.nickname = nickname;
        return true;
    } catch (const std::exception& error) { lanFailure = error.what(); LOG_ERROR(error.what()); return false; }
}

void GameSession::enqueueLanChat(Lan::ChatMessage message) {
    lanChat.push_back(std::move(message));
    while (lanChat.size() > 100) lanChat.pop_front();
}
void GameSession::broadcastLanChat(const Lan::ChatMessage& message) {
    const auto payload = Lan::encodeChat(message);
    enqueueLanChat(message);
    for (auto [id, guest] : guests.ordered()) (void)lanHost.send(id, {Lan::MessageType::Chat, 0, payload});
}
std::vector<Lan::ChatMessage> GameSession::takeLanChat() {
    std::vector<Lan::ChatMessage> messages(lanChat.begin(), lanChat.end());
    lanChat.clear(); return messages;
}
bool GameSession::sendLanChat(const std::string& text) {
    if (!hostingLan() && !lanWorldReady()) return false;
    hostChatTokens = std::min(5.0f, hostChatTokens + static_cast<float>(std::max(0.0, lanNow - hostChatLast)));
    hostChatLast = lanNow;
    if (hostChatTokens < 1) return false;
    try {
        Lan::ChatMessage message{Lan::ChatKind::Message, {}, text};
        const auto payload = Lan::encodeChat(message);
        if (lanJoining) {
            if (!lanClient.send({Lan::MessageType::Chat, 0, payload})) return false;
        } else {
            message.nickname = hostIdentity.nickname; broadcastLanChat(message);
        }
        hostChatTokens -= 1; return true;
    } catch (const Lan::ProtocolError&) { return false; }
}

Platform::LanAdvertisement GameSession::lanAdvertisement() const {
    return {hostIdentity.id, metadata().displayName, Config::GAME_VERSION, lanPort(), Lan::PROTOCOL_VERSION,
        metadata().generationVersion, static_cast<uint8_t>(guests.size() + 1), static_cast<uint8_t>(lanHost.capacity()), lanPvp, std::to_string(lanCompatibility().contentSignature)};
}

std::vector<Lan::RoomPlayer> GameSession::roomRoster() const {
    if (lanJoining) return replicaRoster;
    if (!hostingLan()) return {};
    return guests.roster(hostIdentity.nickname, dimension);
}
