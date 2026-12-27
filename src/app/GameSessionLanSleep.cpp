#include "app/GameSession.h"
#include "game/DimensionRules.h"
#include <algorithm>
#include <cmath>

bool GameSession::beginLanSleep(uint64_t id, glm::ivec3 bed) {
    const auto found = guests.find(id); if (!found) return false;
    auto& guest = *found;
    auto& runtime = simulation(guest.profile.dimension);
    if(guest.dead||guest.loading||guest.player.isSpectator())return false;
    if(respawnAnchorCharge(runtime.world.getBlock(bed.x,bed.y,bed.z))>=0){useRespawnAnchor(id,bed);return false;}
    if(dimensionRules(guest.profile.dimension).bedsExplode&&isBed(runtime.world.getBlock(bed.x,bed.y,bed.z))){explodeRestBlock(guest.profile.dimension,bed);return false;}
    const auto foot = runtime.world.validBedFoot(bed);
    if (!foot || guest.dead || guest.loading || guest.player.isSpectator()) return false;
    guest.profile.beds[static_cast<uint32_t>(guest.profile.dimension)]=*foot;
    if (guest.profile.dimension == DimensionId::Overworld) {guest.profile.bedSpawn = *foot;guest.profile.netherAnchor.reset();}
    if (guest.sleep || !runtime.daylight.isNight() || runtime.entities.hasHostileNear(glm::vec3(*foot), 8)) return false;
    if (dimension == guest.profile.dimension && isSleeping() && sleepBed == *foot) return false;
    if (guests.bedOccupied(guest.profile.dimension, *foot)) return false;
    closeAuthorityWindow(guest.player, runtime, guest.window, guest.windowView);
    guest.fishing.cancel(); guest.player.cancelBowCharge(); guest.wantsMorning = false;
    BedPart part = BedPart::Foot; BedDirection direction = BedDirection::North;
    decodeBed(runtime.world.getBlock(foot->x, foot->y, foot->z), part, direction);
    guest.bed = *foot; guest.sleepFacing = glm::vec3(bedDirectionOffset(direction));
    const double height = blockCollisionHeight(runtime.world.getBlock(foot->x, foot->y, foot->z)) + .01;
    guest.player.setPosition(glm::dvec3(*foot) + glm::dvec3(.5, height, .5));
    guest.sleep = 1; guest.sleepProgress = 0; guest.player.setSleepingVisual(true, 0); guest.lastStateSent = -1;
    return true;
}
void GameSession::finishLanSleep(LanPlayerRuntime& guest) {
    if (!guest.sleep) return;
    guest.sleep = 3; guest.sleepProgress = 0; guest.wantsMorning = false;
    guest.player.setSleepingVisual(true, 1); guest.player.cancelBowCharge(); guest.lastStateSent = -1;
}
void GameSession::updateLanSleep(float dt) {
    for (auto [peer, guest] : guests.ordered()) {
        if (guest.sleep == 1) {
            guest.sleepProgress = std::min(1.0f, guest.sleepProgress + dt / .6f);
            guest.player.setSleepingVisual(true, guest.sleepProgress);
            if (guest.sleepProgress >= 1) guest.sleep = 2;
        } else if (guest.sleep == 3) {
            guest.sleepProgress = std::min(1.0f, guest.sleepProgress + dt / .35f);
            guest.player.setSleepingVisual(true, 1 - guest.sleepProgress);
            if (guest.sleepProgress >= 1) { guest.sleep = 0; guest.player.setSleepingVisual(false, 0); }
        }
        auto& runtime = simulation(guest.profile.dimension);
        if ((guest.sleep == 1 || guest.sleep == 2) && (!runtime.world.validBedFoot(guest.bed) || guest.dead)) finishLanSleep(guest);
    }
    forEachDimension([this](DimensionId id, DimensionSimulation&) { (void)trySkipLanNight(id); });
}
bool GameSession::trySkipLanNight(DimensionId target) {
    if (!hostingLan()) return false;
    size_t eligible = 0, asleep = 0; bool requested = false;
    if (dimension == target && !playerDead && !player.isSpectator()) {
        ++eligible;
        if (sleepState == SleepVisualState::Entering || sleepState == SleepVisualState::Choosing) { ++asleep; requested = hostWantsMorning; }
    }
    for (auto [peer, guest] : guests.ordered()) {
        if (guest.profile.dimension != target || guest.dead || guest.player.isSpectator()) continue;
        ++eligible;
        if (guest.sleep == 1 || guest.sleep == 2) { ++asleep; requested = requested || guest.wantsMorning; }
    }
    auto& runtime = simulation(target);
    const auto& rules = runtime.world.gameRules();
    const auto percent = rules.integer(GameRuleId::PlayersSleepingPercentage);
    const size_t required = static_cast<size_t>(std::max<int64_t>(1, (static_cast<int64_t>(eligible) * percent + 99) / 100));
    if (!requested || asleep < required) return false;
    if (rules.boolean(GameRuleId::AdvanceTime)) runtime.daylight.resetMorning();
    if (Plugins::dimensionContent(target).weather==MC_WEATHER_NORMAL && rules.boolean(GameRuleId::AdvanceWeather)) runtime.weather.setWeather(WeatherType::Clear);
    if (dimension == target) finishSleep({});
    for (auto [peer, guest] : guests.ordered()) if (guest.profile.dimension == target) finishLanSleep(guest);
    return true;
}
bool GameSession::travelLanPlayer(LanPlayerRuntime& guest, DimensionId target, bool respawn, std::optional<glm::dvec3> destination) {
    if(!Plugins::validDimension(target))return false;
    bool anchorUsed=false;
    if(respawn&&guest.profile.netherAnchor&&(guest.profile.dimension==DimensionId::Overworld||guest.profile.dimension==DimensionId::Nether)) {
        guest.pendingRespawn=true;
        const auto landing=consumeAnchorRespawn(*guest.profile.netherAnchor);
        if(landing.status==AnchorRespawnStatus::Pending)return false;
        if(landing.status==AnchorRespawnStatus::Ready){destination=landing.position;target=DimensionId::Nether;anchorUsed=true;}
        else guest.profile.netherAnchor.reset();
    }
    const auto targetId=static_cast<uint32_t>(target),sourceId=static_cast<uint32_t>(guest.profile.dimension);
    std::optional<glm::dvec3> preferred;
    if(destination)preferred=destination;
    else if(!respawn&&guest.profile.positioned[targetId])preferred=guest.profile.positions[targetId];
    std::optional<glm::ivec3> bed;
    if(respawn&&!anchorUsed){auto it=guest.profile.beds.find(targetId);if(it!=guest.profile.beds.end())bed=it->second;else if(target==DimensionId::Overworld)bed=guest.profile.bedSpawn;}
    const auto landing=anchorUsed?destination:dimensionLanding(target,preferred,bed);if(!landing)return false;
    if(respawn&&bed&&!ensureDimension(target).world.validBedFoot(*bed)) {
        guest.profile.beds.erase(targetId);
        if(target==DimensionId::Overworld)guest.profile.bedSpawn.reset();
    }
    auto& old=simulation(guest.profile.dimension);old.entities.dismount(guest.player.roomPlayerId());closeAuthorityWindow(guest.player,old,guest.window,guest.windowView);
    auto position=guest.player.getPosition();
    if(guest.player.onGround())guest.profile.safePositions[sourceId]=position;
    if(position.y<Config::WORLD_MIN_Y){auto safe=guest.profile.safePositions.find(sourceId);if(safe!=guest.profile.safePositions.end())position=safe->second;}
    guest.profile.positions[sourceId]=position;guest.profile.positioned[sourceId]=true;
    auto& runtime=ensureDimension(target);guest.profile.dimension=target;
    guest.profile.positions[targetId]=*landing;guest.profile.positioned[targetId]=true;
    guest.player.bindWorld(runtime.world,&runtime.entities);guest.player.setPosition(*landing);
    if(respawn){guest.player.survivalStats().resetAfterRespawn();guest.player.statusEffects().clear();guest.player.resetDamageImmunity();guest.player.extinguish();guest.dead=false;}
    guest.pendingRespawn=false;guest.sleep=0;guest.wantsMorning=false;guest.player.setSleepingVisual(false,0);
    guest.fishing.cancel();guest.input.clearVirtual();guest.pendingInputs.clear();guest.buttons=guest.appliedButtons=0;
    guest.loading = true;
    HostReplication::beginTravel(guest);
    saveLanPlayer(guest);updateLanInterests();return true;
}
