#include "debug/PerformanceStages.h"
#include "app/GameSession.h"
#include "entity/EntityPresenter.h"

#include "Config.h"
#include "game/EntityTransferJournal.h"
#include "game/SaveStore.h"
#include "game/SurvivalSession.h"
#include "plugins/Runtime.h"
#include "renderer/GameRenderer.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include "core/InputCodes.h"
#include "debug/Log.h"
#include <limits>
#include <cmath>

namespace { constexpr float autosaveIntervalSeconds = 30.0f; }

void GameSession::simulationDebugKey(int key,int modifiers) {
    if (hostingLan() || lanJoining || !showSimulationStats ||
        worldMetadata.gameRules.boolean(GameRuleId::ReducedDebugInfo)) return;
    auto& trace=world().simulationTrace();
    if (key==Key::F6) {
        coordinator.paused=!coordinator.paused;
        coordinator.advanceOne=false;
    } else if (key==Key::F7 && coordinator.paused && !coordinator.running) {
        coordinator.advanceOne=true;
    } else if (key==Key::F8) {
        const bool position=(modifiers & KeyModifier::Control)!=0;
        const bool region=(modifiers & KeyModifier::Shift)!=0;
        trace.enabled=position || region || !trace.enabled;
        trace.position.reset();
        trace.region.reset();
        if(trace.enabled) {
            trace.history.clear();
            const auto cell=player.getHighlightedBlock().value_or(glm::ivec3(glm::floor(player.getPosition())));
            const auto target=Redstone::position(cell);
            if(position)trace.position=target;
            else if(region)trace.region=BlockUpdateScheduler::chunk(target);
        }
    } else if (key==Key::F9) {
        std::ofstream out(dataDirectory/"simulation-events.csv");
        out<<"tick,dimension,x,y,z,kind,due,sequence,generation,value,payload\n";
        for (const auto& row:trace.history) {
            const auto& e=row.event;
            out<<row.tick<<','<<unsigned(dimension)<<','<<e.position.x<<','<<e.position.y<<','
               <<e.position.z<<','<<unsigned(e.kind)<<','<<e.due<<','<<e.sequence<<','
               <<e.identity<<','<<unsigned(e.value)<<','<<e.payload<<'\n';
        }
        out.close();
        if (!out) LOG_WARN("Simulation trace export failed");
        // Build pressure data only on explicit export. Dormant boundary
        // dependencies have no deadline and must not inflate waiting times.
        std::ofstream pressure(dataDirectory/"simulation-pressure.csv");
        pressure<<"dimension,tick,in_progress,chunk_x,chunk_z,kind,queued,waiting_boundary,overdue,max_late_ticks\n";
        struct Pressure { size_t queued=0,waiting=0,overdue=0; uint64_t late=0; };
        for(size_t id=0;id<simulations.size();++id) {
            const auto& runtime=simulations[id];
            if(!runtime || !runtime->initialized)continue;
            const auto snapshot=runtime->world.scheduledSnapshot();
            std::map<std::tuple<int,int,Redstone::EventKind>,Pressure> groups;
            for(const auto& event:snapshot.events) {
                const auto [cx,cz]=BlockUpdateScheduler::chunk(event.position);
                auto& row=groups[{cx,cz,event.kind}];
                ++row.queued;
                if(event.due==UINT64_MAX) {
                    ++row.waiting;
                    continue;
                }
                const auto now=event.phase()==2?runtime->ticks:snapshot.tick;
                if(event.due<now) {
                    ++row.overdue;
                    row.late=std::max(row.late,now-event.due);
                }
            }
            for(const auto& [group,row]:groups) {
                const auto [cx,cz,kind]=group;
                pressure<<id<<','<<runtime->ticks<<','<<coordinator.running<<','<<cx<<','<<cz<<','
                        <<unsigned(kind)<<','<<row.queued<<','<<row.waiting<<','<<row.overdue<<','<<row.late<<'\n';
            }
        }
        pressure.close();
        if(!pressure)LOG_WARN("Simulation pressure export failed");
        std::ofstream timing(dataDirectory/"simulation-timing.csv");
        timing<<"commit,mspt,interval_ms\n";
        const auto& history=coordinator.history;
        const size_t first=coordinator.samples-std::min(history.size(),coordinator.samples);
        for(size_t i=first;i<coordinator.samples;++i) {
            const auto& sample=history[i%history.size()];
            timing<<i+1<<','<<sample.milliseconds<<',';
            if(i>first) timing<<std::chrono::duration<double,std::milli>(
                sample.end-history[(i-1)%history.size()].end).count();
            timing<<'\n';
        }
        timing.close();
        if(!timing)LOG_WARN("Simulation timing export failed");
    }
}

GameSession::SimulationStats GameSession::simulationStats() const {
    SimulationStats result;
    result.debt=coordinator.debtNs/Config::GAME_TICK_NS;
    result.continuations=coordinator.continuations;
    const auto& history=coordinator.history;
    const auto count=std::min(coordinator.samples,history.size());
    if(!count)return result;
    std::array<double,600> times{};
    for(size_t i=0;i<count;++i) {
        times[i]=history[i].milliseconds;
        result.mspt+=times[i];
    }
    result.mspt/=count;
    std::sort(times.begin(),times.begin()+count);
    // Nearest rank keeps the slowest tick in P99 for small sample sets.
    result.p95=times[(count*95-1)/100];
    result.p99=times[(count*99-1)/100];
    const auto span=std::min<size_t>(count,101);
    const auto latest=history[(coordinator.samples-1)%history.size()].end;
    const auto oldest=history[(coordinator.samples-span)%history.size()].end;
    const double seconds=std::chrono::duration<double>(latest-oldest).count();
    // Report sustained game time up to the configured logical rate. A
    // burst after streaming repays debt. Raw intervals remain in the CSV.
    if(seconds>0)result.tps=std::min(1e9/Config::GAME_TICK_NS,double(span-1)/seconds);
    return result;
}

glm::dvec3 GameSession::cameraOffset() const {
    if(lanJoining || !coordinator.hasPose || playerDead || isSleeping())return {};
    const auto delta=coordinator.current-coordinator.previous;
    if(glm::dot(delta,delta)>16 || glm::distance(presentedPlayer().getPosition(),coordinator.current)>4)return {};
    const double alpha=std::clamp(double(coordinator.debtNs)/Config::GAME_TICK_NS,0.,1.);
    return glm::mix(coordinator.previous,coordinator.current,alpha)-presentedPlayer().getPosition();
}

void GameSession::updatePlaying(
    float dt, IGameRenderer* renderer, const Feedback& feedback, bool localControl,
    std::optional<RuntimeClock::Tick> elapsedNs) {
    if (saveStore && EntityTransferJournal::exists(saveStore->worldDirectory())) {
        setLocalControl(false);
        return;
    }
    if (!localControl) setLocalControl(false);
    if (lanJoining) {
        updateReplica(dt, renderer, feedback);
        return;
    }

    if (coordinator.paused && (!showSimulationStats || hostingLan() ||
        worldMetadata.gameRules.boolean(GameRuleId::ReducedDebugInfo))) {
        coordinator.paused=coordinator.advanceOne=false;
    }
    if (simulationPaused()) {
        dt=0;
        if (!coordinator.running && !coordinator.advanceOne) {
            world().enqueueMeshBuilds();
            world().processCompletedMeshes(renderer,Config::MESH_UPLOADS_PER_FRAME);
            advanceAutosave(feedback.autosaveFlushError);
            return;
        }
        if (coordinator.advanceOne) {
            coordinator.debtNs=std::max<int64_t>(coordinator.debtNs,Config::GAME_TICK_NS);
        }
    }
    const Plugins::ActorScope actorScope(pluginContext());
    constexpr float step = .05f;
    const auto deadline = std::chrono::steady_clock::now() +
        feedback.simulationSlice.value_or(std::chrono::milliseconds(Config::SIMULATION_SLICE_MS));
    size_t fluidRemaining = Config::FLUID_UPDATES_PER_FRAME;
    float autosaveElapsed = 0.0f;
    if (!simulationPaused()) {
        const auto elapsed=elapsedNs.value_or(RuntimeClock::fromSeconds(dt));
        const auto remaining=static_cast<uint64_t>(std::numeric_limits<int64_t>::max()-coordinator.debtNs);
        autosaveElapsed = static_cast<float>(RuntimeClock::seconds(elapsed));
        coordinator.debtNs+=static_cast<int64_t>(std::min(remaining,elapsed));
    }
    // Streaming may progress while no logical time advances. Once the tick
    // starts, completing a worker job cannot change its active chunk list.
    waitingForTerrain=false;
    const auto prepare=[&]() {
        Perf::Phase trace{Perf::Streaming,{"stream.prepare"}};
        updateLanInterests();
        bool ready=true;
        std::vector<DimensionSimulation*> occupied;
        for(size_t index=0;index<simulations.size();++index) {
            if(!simulations[index] || !simulations[index]->initialized) continue;
            // Loading guests still need terrain supplied around their spawn.
            auto& runtime = *simulations[index];
            glm::dvec3 center = player.getPosition();
            if (index != static_cast<size_t>(dimension)) {
                const auto found = std::find_if(guests.begin(), guests.end(), [index](const auto& entry) {
                    return static_cast<size_t>(entry.second->profile.dimension) == index;
                });
                if (found == guests.end()) continue;
                center = found->second->player.getPosition();
            }
            occupied.push_back(&runtime);
            const bool mayGenerate = index != static_cast<size_t>(dimension) || !player.isSpectator() ||
                worldMetadata.gameRules.boolean(GameRuleId::SpectatorsGenerateChunks) ||
                std::any_of(guests.begin(), guests.end(), [index](const auto& entry) {
                    return static_cast<size_t>(entry.second->profile.dimension) == index;
                });
            // A manually supplied scene has no generation pipeline. In a
            // streamed world, activate the full simulation footprint together.
            const int radius=terrainGenerated && runtime.world.hasGenerationWorkers()
                ?services.simulationDistance:-1;
            if (mayGenerate) {
                Perf::Scope traceUpdate{"stream.request"};
                runtime.world.update(center, 0, index == static_cast<size_t>(dimension) ?
                    glm::dvec3(player.velocity()) : glm::dvec3(0),radius);
                runtime.world.enqueueGeneration();
            }
            {
                Perf::Scope traceCompleted{"stream.commit"};
                runtime.world.processCompletedGenerations();
            }
            if (!mayGenerate || !terrainGenerated) continue;
            const auto required=[&](const glm::dvec3& p,int viewDistance,int simulationRadius) {
                const int cx=World::worldToChunkX(p.x),cz=World::worldToChunkZ(p.z);
                const int extent=simulationRadius>=0?simulationRadius:1;
                const int limit=simulationRadius>=0?simulationRadius:viewDistance;
                for(int dx=-extent;dx<=extent;++dx)for(int dz=-extent;dz<=extent;++dz) {
                    if(dx*dx+dz*dz>limit*limit)continue;
                    if(runtime.world.chunkState(cx+dx,cz+dz)!=World::QueryState::Known)return false;
                }
                return true;
            };
            if(index==static_cast<size_t>(dimension) && !player.isSpectator())
                ready &= required(player.getPosition(),Config::RENDER_DISTANCE,radius);
            for(const auto& entry:guests) {
                auto& guest=*entry.second;
                if (static_cast<size_t>(guest.profile.dimension)!=index) continue;
                const bool available=required(guest.player.getPosition(),guest.radius,radius);
                // Bootstrap readiness belongs to streaming. A newly admitted
                // guest can receive state before the first movement tick.
                if (guest.loading && (available || required(guest.player.getPosition(),guest.radius,-1))) {
                    guest.loading=false;
                    guest.lastStateSent=-1;
                }
                if (!guest.dead && (!guest.loading || radius>=0)) ready &= available;
            }
        }
        if(ready) {
            Perf::Scope traceSync{"stream.entities"};
            for(auto* model:occupied)model->entities.syncChunks();
        }
        // Finish pending landing requests when their chunks arrive even if
        // this frame has no movement tick to run.
        for (auto& entry:guests) {
            auto& guest=*entry.second;
            if (guest.pendingRespawn) travelLanPlayer(guest,deathDimension(guest.profile.dimension),true);
        }
        waitingForTerrain=!ready;
        return ready;
    };
    // Commands and external damage can kill an actor between ticks. Commit
    // that transition before catch-up can update or respawn the actor.
    if (!coordinator.running && player.isSurvival() && !playerDead && player.survivalStats().dead()) {
        processPlayerDeath(feedback);
        return;
    }
    // Publish at most once per frame and only from a complete world. A
    // continuation can commit and start another partial tick in one frame.
    bool scenePublished=false;
    const auto publishScene=[&] {
        Perf::Scope publishTrace{"mesh.upload + lod"};
        world().enqueueMeshBuilds();
        world().processCompletedMeshes(renderer, Config::MESH_UPLOADS_PER_FRAME);
        world().updateLod(player.getPosition());
        world().processCompletedLod(renderer);
        scenePublished=true;
    };
    unsigned starts = 0;
    if (!coordinator.running && coordinator.debtNs<Config::GAME_TICK_NS) prepare();
    while (coordinator.running || (coordinator.debtNs >= Config::GAME_TICK_NS &&
                                    starts < Config::MAX_TICK_STARTS)) {
        const auto sliceStart=TickCoordinator::Clock::now();
        if (!coordinator.running) {
            if(!prepare())break;
            // A suspended tick may move or delete actors before the next draw.
            // Keep a compact presentation copy, never a second simulation.
            if(!coordinator.scene)
                coordinator.scene=std::make_unique<TickCoordinator::Scene>(player,dayNightCycle(),weather(),fishing.view());
            else {
                auto& scene=*coordinator.scene;
                scene.actor=player;
                scene.day=dayNightCycle();
                scene.sky=weather();
                scene.line=fishing.view();
            }
            if(const auto* presenter=entityPresenter())presenter->beginTick(entities());
            // Peers are ordered by ID. Each queue retains the strictly increasing
            // action sequence accepted by applyLanAction.
            for(auto& [peer,guest]:guests) {
                if(guest->pendingPluginCommands.empty())continue;
                const Plugins::ActorScope guestScope({peer,static_cast<uint32_t>(guest->profile.dimension),MC_HOST});
                for(const auto& command:guest->pendingPluginCommands) {
                    if(command.epoch!=guest->chunkEpoch || guest->loading || guest->dead || guest->sleep)continue;
                    if(!Plugins::commandDispatcher() || !Plugins::commandDispatcher()(command.command)) {
                        const Lan::ChatMessage message{Lan::ChatKind::Message,"","Plugin command unavailable or restricted to the host"};
                        (void)lanHost.send(peer,{Lan::MessageType::Chat,0,Lan::encodeChat(message)});
                    }
                    if(!Plugins::runtimeFault().empty())return;
                }
                guest->pendingPluginCommands.clear();
            }
            auto pluginUpdate=Plugins::event(MC_UPDATE_PRE);
            pluginUpdate.dt=step;
            coordinator.tickOrigin=player.getPosition();
            for(int i=0;i<3;++i) pluginUpdate.player[i]=coordinator.tickOrigin[i];
            Plugins::dispatch(pluginUpdate);
            if (!Plugins::runtimeFault().empty()) return;
            updateSleepState(step,feedback);
            ++starts;
            coordinator.advanceOne=false;
            applyLocalInput(feedback);
            // The guest sleep vote may change daylight and weather. Evaluate
            // it exactly once, never in the middle of a suspended tick.
            updateLanSleep(step);
            updateDaylight(step,true);
            updateRainExposure(feedback);
            if (!playerDead && (terrainGenerated || !hostingLan())) {
                if (coordinator.hasMovement) player.handleMovement(coordinator.movement,step);
                player.update(step);
            }
            coordinator.movement.beginFrame();
            if (!Plugins::runtimeFault().empty()) return;
            updateFishing(step);
            processFishingFeedback(feedback);
            updateLanPlayers(step);
            coordinator.running = true;
        }
        const bool complete=updateDimensions(feedback, fluidRemaining, deadline);
        const auto end=TickCoordinator::Clock::now();
        coordinator.workMs+=std::chrono::duration<double,std::milli>(end-sliceStart).count();
        if (!complete) {
            ++coordinator.continuations;
            break;
        }
        if (!commitHostTick(feedback)) return;
        // Do not simulate extra catch-up ticks after the last benchmark action.
        if (benchmarkEndTick && performanceTick()>=*benchmarkEndTick) break;
        if(!scenePublished && coordinator.debtNs>=Config::GAME_TICK_NS &&
           starts<Config::MAX_TICK_STARTS)publishScene();
        // A catch-up frame may finish one tick and suspend the next.
        // Keep a commit boundary available for an overdue snapshot.
        if (saveStore && terrainGenerated && !autosaveStep &&
            autosaveSeconds + autosaveElapsed >= autosaveIntervalSeconds) break;
        // Give transport a commit boundary before freezing another input set.
        if (!deferredLan.joined.empty() || !deferredLan.left.empty() || !deferredLan.messages.empty() ||
            simulationPaused() || std::chrono::steady_clock::now() >= deadline) break;
        // Polling skips unfinished ticks. Publish before starting a catch-up
        // tick so a long continuation cannot starve outgoing snapshots.
        if (hostingLan() && coordinator.debtNs >= Config::GAME_TICK_NS &&
            starts < Config::MAX_TICK_STARTS) {
            sendLanStates();
            sendLanEntities();
            sendLanChunks();
        }
    }
    if (!coordinator.running) {
        // Also drain events generated by commands while the tick clock is idle.
        processGuestDeaths();
        processWorldEvents(feedback);
        processPlayerDeath(feedback);
    }
    dt = std::min(dt, .1f);
    particles.update(world(), player.getPosition(), dt, weather().rainGradient(),
                     worldMetadata.seed ^ survivalTicks(), dimension,
                     dayNightCycle().evaluate().daylight);
    for (auto& lightning : lightningEvents) lightning.seconds -= dt;
    lightningEvents.erase(std::remove_if(
        lightningEvents.begin(), lightningEvents.end(),
        [](const LightningEvent& event) { return event.seconds <= 0.0f; }),
        lightningEvents.end());

    if (!Plugins::runtimeFault().empty()) return;
    if (!coordinator.running) {
        if(const auto* presenter=entityPresenter()) {
            const bool interpolate=coordinator.hasPose && !simulationPaused() &&
                glm::distance(player.getPosition(),coordinator.current)<=4;
            presenter->setInterpolation(interpolate?double(coordinator.debtNs)/Config::GAME_TICK_NS:1.);
        }
        if(!scenePublished)publishScene();
        saveActiveDimensionState();
    }
    updateAutosave(autosaveElapsed, feedback);
}

void GameSession::updateSleepState(float dt, const Feedback& feedback) {
    if (sleepState == SleepVisualState::Entering) {
        sleepProgress = std::min(1.0f, sleepProgress + dt / 0.6f);
        player.setSleepingVisual(true, sleepProgress);
        if (sleepProgress >= 1.0f) sleepState = SleepVisualState::Choosing;
    } else if (sleepState == SleepVisualState::Leaving) {
        sleepProgress = std::min(1.0f, sleepProgress + dt / 0.35f);
        player.setSleepingVisual(true, 1.0f - sleepProgress);
        if (sleepProgress >= 1.0f) {
            sleepState = SleepVisualState::Awake;
            player.setSleepingVisual(false, 0.0f);
            sleepProgress = 0.0f;
            if (feedback.sleepEnded) feedback.sleepEnded();
        }
    }
    if ((sleepState == SleepVisualState::Entering ||
         sleepState == SleepVisualState::Choosing) &&
        !world().validBedFoot(sleepBed))
        cancelSleep(feedback);
}

void GameSession::updateRainExposure(const Feedback& feedback) {
    const glm::dvec3 playerEye = player.getEyePosition();
    const int rainX = static_cast<int>(std::floor(playerEye.x));
    const int rainY = static_cast<int>(std::floor(playerEye.y));
    const int rainZ = static_cast<int>(std::floor(playerEye.z));
    const bool rainExposure = weather().raining() &&
        world().precipitationAt(rainX, rainY, rainZ) == PrecipitationType::Rain &&
        world().hasSkyAccess(rainX, rainY, rainZ);
    player.setRainExposure(rainExposure);
    if (feedback.setRainVolume)
        feedback.setRainVolume(
            weather().rainGradient() * (rainExposure ? 0.72f : 0.06f));
}

void GameSession::processFishingFeedback(const Feedback& feedback) {
    for (const auto& event : fishingFeedback) {
        Lan::GameEvent remote; remote.kind = Lan::EventKind::Fishing; remote.dimension = dimension; remote.position = event.position; remote.flags = static_cast<uint8_t>(event.kind);
        broadcastGameEvent(remote);
        if (feedback.playFishing && event.kind != FishingEventKind::Approach)
            feedback.playFishing(event.kind);
        if (event.kind == FishingEventKind::Splash || event.kind == FishingEventKind::Bite ||
            event.kind == FishingEventKind::Approach) particles.emitFishingSplash(event.position,
                event.kind == FishingEventKind::Bite);
        if (event.kind == FishingEventKind::Bite && feedback.rumble) feedback.rumble(.4f,160);
    }
    fishingFeedback.clear();
}

bool GameSession::updateDimensions(const Feedback& feedback, size_t& fluidUpdatesRemaining,
                                    std::chrono::steady_clock::time_point deadline) {
    using Phase = DimensionSimulation::Phase;
    bool pending = false;
    const size_t first = coordinator.cursor;
    for (size_t offset = 0; offset < simulations.size(); ++offset) {
        const size_t index = (first + offset) % simulations.size();
        if (!simulations[index] || !simulations[index]->initialized) continue;
        std::vector<EntityPlayerView> views;
        if (index == static_cast<size_t>(dimension))
            views.push_back({0, &player, player.isSurvival() && !playerDead && (terrainGenerated || !hostingLan()), !player.isSpectator() && !playerDead && (terrainGenerated || !hostingLan()), terrainGenerated || !hostingLan()});
        for (auto& entry : guests) {
            auto& guest = *entry.second;
            if (static_cast<size_t>(guest.profile.dimension) == index && !guest.loading)
                views.push_back({entry.first, &guest.player, guest.player.isSurvival() && !guest.dead,
                                 !guest.player.isSpectator() && !guest.dead});
        }
        auto& runtime = *simulations[index];
        if (runtime.phase==Phase::Complete) continue;
        if (views.empty() && runtime.phase == Phase::Idle) continue;
        if (offset && std::chrono::steady_clock::now() >= deadline) {
            coordinator.cursor = index;
            return false;
        }
        if (!simulateDimension(static_cast<DimensionId>(index), views,
                index == static_cast<size_t>(dimension) ? feedback : Feedback{}, fluidUpdatesRemaining, deadline))
            pending = true;

    }
    if (pending) {
        coordinator.cursor = (first+1) % simulations.size();
        return false;
    }
    // Only snapshot transactions once all dimensions have finished writing.
    for (size_t index = 0; index < simulations.size(); ++index) {
        auto& runtime = simulations[index];
        if (!runtime || runtime->phase != Phase::Complete) continue;
        publishBlockTransactions(static_cast<DimensionId>(index));
        ++runtime->ticks;
        runtime->phase = Phase::Idle;
    }
    coordinator.running = false;
    coordinator.cursor = 0;
    coordinator.debtNs -= Config::GAME_TICK_NS;
    return true;
}

void GameSession::finishPendingTick() {
    if (!coordinator.running) return;
    const Plugins::ActorScope actorScope(pluginContext());
    size_t budget = std::numeric_limits<size_t>::max();
    while (!updateDimensions({}, budget, std::chrono::steady_clock::time_point::max())) {}
    commitHostTick({});
}

bool GameSession::commitHostTick(const Feedback& feedback) {
    coordinator.history[coordinator.samples++%coordinator.history.size()]={
        TickCoordinator::Clock::now(),coordinator.workMs};
    coordinator.workMs=0;
    coordinator.previous=coordinator.hasPose?coordinator.current:player.getPosition();
    coordinator.current=player.getPosition();
    coordinator.hasPose=true;
    if (updatePortals(.05f,feedback)) {
        if(services.flushPluginOperations && Plugins::runtimeFault().empty())services.flushPluginOperations();
        coordinator.hasPose=false;
        return false;
    }
    processGuestDeaths();
    processWorldEvents(feedback);
    processPlayerDeath(feedback);
    if (!Plugins::runtimeFault().empty()) return false;
    auto post=Plugins::event(MC_UPDATE_POST);
    post.dt=.05f;
    for(int i=0;i<3;++i) post.player[i]=coordinator.tickOrigin[i];
    Plugins::dispatch(post);
    if(!Plugins::runtimeFault().empty())return false;
    if(services.flushPluginOperations)services.flushPluginOperations();
    if (feedback.tickCommitted) feedback.tickCommitted();
    return Plugins::runtimeFault().empty();
}

void GameSession::processGuestDeaths() {
    for (auto& entry : guests) {
        auto& guest = *entry.second;
        if (!guest.dead && guest.player.isSurvival() && guest.player.survivalStats().dead()) {
            guest.dead = true;
            guest.sleep = 0; guest.wantsMorning = false; guest.player.setSleepingVisual(false, 0);
            guest.fishing.cancel();
            auto& runtime = *simulations[static_cast<size_t>(guest.profile.dimension)];
            closeAuthorityWindow(guest.player, runtime, guest.window, guest.windowView);
            if (!worldMetadata.gameRules.boolean(GameRuleId::KeepInventory)) {
                runtime.entities.spawnExperience(guest.player.getPosition(),guest.player.experience().deathDrop());
                guest.player.experience().clear();
            }
            if (!worldMetadata.gameRules.boolean(GameRuleId::KeepInventory))
                for (const auto& stack : takeDeathDrops(guest.player.inventory()))
                    runtime.entities.spawnItem(guest.player.getPosition() + glm::dvec3(0, .5, 0), stack);
            if (worldMetadata.gameRules.boolean(GameRuleId::ImmediateRespawn))
                travelLanPlayer(guest, deathDimension(guest.profile.dimension), true);
        }
    }
}

void GameSession::processWorldEvents(const Feedback& feedback) {
    for (size_t index = 0; index < simulations.size(); ++index) if (simulations[index]) {
        auto& runtime = *simulations[index];
        for (const auto& position : runtime.entities.takeExplosionEvents()) {
            Lan::GameEvent event; event.kind = Lan::EventKind::Explosion; event.dimension = static_cast<DimensionId>(index); event.position = position;
            if (hostingLan()) broadcastGameEvent(event, false, true);
            else if (index == static_cast<size_t>(dimension) && lanEvents.size() < 256) lanEvents.push_back(event);
        }
        for (const auto& sound : runtime.world.takeInteractionSounds()) {
            Lan::GameEvent event; event.kind = Lan::EventKind::Interaction; event.dimension = static_cast<DimensionId>(index); event.position = sound.position;
            event.flags = (sound.metal ? 1 : 0) | (sound.opening ? 2 : 0) | (sound.button ? 4 : 0);
            if (sound.workstation != 255) { event.kind = Lan::EventKind::Workstation; event.flags = sound.workstation; }
            if (hostingLan()) broadcastGameEvent(event, false, true);
            else if (index == static_cast<size_t>(dimension) && lanEvents.size() < 256) lanEvents.push_back(event);
        }
    }
    presentLanEvents(feedback); lanEventsSent = 0;
    if(feedback.playExperience && player.experiencePickups()!=observedExperiencePickups)
        feedback.playExperience(player.experienceLevelSounds()!=observedExperienceLevelSounds);
    observedExperiencePickups=player.experiencePickups();observedExperienceLevelSounds=player.experienceLevelSounds();
}

void GameSession::processPlayerDeath(const Feedback& feedback) {
    if (player.isSurvival() && !playerDead && player.survivalStats().dead()) {
        beginPlayerDeath();
        if (worldMetadata.gameRules.boolean(GameRuleId::ShowDeathMessages) && feedback.playerDeathMessage)
            feedback.playerDeathMessage();
        if (worldMetadata.gameRules.boolean(GameRuleId::ImmediateRespawn)) {
            respawn(RuntimeClock{}.now());
            if(worldLoadingPending()&&feedback.dimensionLoading)feedback.dimensionLoading();
        } else if (feedback.playerDied) feedback.playerDied();
    }
}

void GameSession::updateAutosave(float dt, const Feedback& feedback) {
    autosaveSeconds = std::min(autosaveIntervalSeconds, autosaveSeconds + dt);
    // Only a previously captured immutable snapshot may advance mid-tick.
    if (autosaveSeconds >= autosaveIntervalSeconds && !coordinator.running &&
        !autosaveStep && saveStore && terrainGenerated &&
        !EntityTransferJournal::exists(saveStore->worldDirectory())) {
        requestAutosave(feedback.autosaveMetadataError);
        autosaveSeconds = 0.0f;
    }
    advanceAutosave(feedback.autosaveFlushError);
}

void GameSession::tickLightning(DimensionSimulation& runtime, const Feedback& feedback) {
    auto& weather = runtime.weather;
    auto& world = runtime.world;
    const auto survivalTicks = runtime.ticks + 1;
    if (!weather.thundering()) return;
    auto hash = [](uint64_t value) {
        value ^= value >> 30;
        value *= 0xbf58476d1ce4e5b9ULL;
        value ^= value >> 27;
        value *= 0x94d049bb133111ebULL;
        return value ^ (value >> 31);
    };
    for (const Chunk* chunk : world.getSimulationChunks()) {
        if (!chunk->generated.load()) continue;
        uint64_t random = worldMetadata.seed ^ survivalTicks * 131ULL;
        random ^= static_cast<uint64_t>(static_cast<uint32_t>(chunk->cx));
        random ^= static_cast<uint64_t>(static_cast<uint32_t>(chunk->cz)) << 32;
        random = hash(random);
        if (random % 100000 != 0) continue;
        const int x = chunk->worldX() + static_cast<int>((random >> 17) % 16);
        const int z = chunk->worldZ() + static_cast<int>((random >> 25) % 16);
        const int strikeY = world.getSurfaceY(x, z) + 1;
        const glm::ivec3 strike(x, strikeY, z);
        std::vector<EntityPlayerView> affected;
        if (&runtime == &simulation()) affected.push_back({0, &player, !playerDead, !playerDead, terrainGenerated});
        for (auto& entry : guests) if (entry.second->profile.dimension == runtime.world.dimension())
            affected.push_back({entry.first, &entry.second->player, !entry.second->dead, !entry.second->dead, !entry.second->loading});
        runtime.entities.strikeLightning(affected, strike);
        const glm::dvec3 delta = glm::dvec3(strike) - player.getPosition();
        const float distance = static_cast<float>(glm::length(delta));
        if (feedback.playThunder)
            feedback.playThunder(
                std::clamp(static_cast<float>(delta.x) / 32.0f, -1.0f, 1.0f),
                std::clamp(1.0f - distance / 160.0f, 0.18f, 1.0f));
        if (feedback.rumble)
            feedback.rumble(
                std::clamp(1.0f - distance / 48.0f, .12f, .8f), 220);
        if (world.getBlock(x, strikeY, z) == BlockId::AIR ||
            world.getBlock(x, strikeY, z) == BlockId::SNOW_LAYER)
            world.setBlock(x, strikeY, z, BlockId::FIRE);
        Lan::GameEvent remote; remote.kind = Lan::EventKind::Lightning; remote.dimension = runtime.world.dimension(); remote.position = strike;
        broadcastGameEvent(remote);
        if (&runtime == &simulation()) {
            lightningEvents.push_back({glm::dvec3(strike), 0.5f});
            particles.appendLightning(glm::dvec3(strike));
        }
    }
}
