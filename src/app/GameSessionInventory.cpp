#include "app/GameSession.h"

InventoryWindowView GameSession::inventoryWindow() const {
    if (lanJoining) return replicaWindow;
    // All windows and commands are queried on the main thread. Refreshing a
    // snapshot also invalidates a destroyed/out-of-range authority window.
    auto& session = const_cast<GameSession&>(*this);
    return session.hostWindow.snapshot(session.player, session.simulation());
}
void GameSession::openInventoryWindow(InventoryWindowKind kind, glm::ivec3 position) {
    if (!usesInventoryCommands()) return;
    if (!lanJoining) finishPendingTick();
    if (lanJoining) {
        Lan::GameAction action; action.kind = Lan::ActionKind::OpenWindow; action.windowKind = kind; action.position = position;
        queueReplicaAction(std::move(action)); return;
    }
    (void)hostWindow.open(player, simulation(), kind, position);
}
void GameSession::submitInventoryAction(InventoryAction action) {
    if (!usesInventoryCommands()) return;
    if (!lanJoining) finishPendingTick();
    if (lanJoining) {
        Lan::GameAction command; command.kind = Lan::ActionKind::Inventory; command.inventory = std::move(action);
        queueReplicaAction(std::move(command)); return;
    }
    if (hostWindow.submit(player, simulation(), std::move(action))) validateFishingRod();
}
void GameSession::closeInventoryWindow() {
    if (!usesInventoryCommands()) return;
    if (!lanJoining) finishPendingTick();
    if (lanJoining) { Lan::GameAction action; action.kind = Lan::ActionKind::CloseWindow; queueReplicaAction(std::move(action)); }
    else hostWindow.close(player, simulation());
}
bool GameSession::queueReplicaAction(Lan::GameAction action) {
    if (!lanWorldReady() || !replica.queue(std::move(action))) return false;
    sendReplicaAction();
    return true;
}
void GameSession::sendReplicaAction() {
    if (lanClient.state() != Lan::Client::State::Connected) return;
    const auto action = replica.nextAction(replicaWindow);
    if (action && lanClient.send({Lan::MessageType::Action, 0, Lan::encodeGameAction(*action)}))
        replica.sent(action->sequence);
}
void GameSession::applyLanAction(LanPlayerRuntime& guest, const Lan::GameAction& action) {
    if(persistence.transferPending())return;
    if (action.sequence <= guest.actionAcknowledged) return;
    guest.actionAcknowledged = action.sequence; guest.lastStateSent = -1;
    if (action.epoch != guest.chunkEpoch) return;
    auto& runtime = simulation(guest.profile.dimension);
    const auto actorEvent=guest.player.pluginEvent(MC_USE_PRE);
    const Plugins::ActorScope actor({actorEvent.player_id,actorEvent.dimension,MC_HOST});
    if (action.kind == Lan::ActionKind::PluginCommand) {
        if(guest.loading||guest.dead||guest.sleep||action.command.empty()||action.command.front()!='/')return;
        guest.chatTokens=std::min(5.0f,guest.chatTokens+static_cast<float>(std::max(0.0,lanNow-guest.chatLast)));
        guest.chatLast=lanNow;if(guest.chatTokens<1)return;guest.chatTokens-=1;
        // Transport admission and rate limiting happen here. Gameplay callbacks
        // wait for the next input freeze, even across multiple network polls.
        if(guest.pendingPluginCommands.size()>=Lan::MAX_QUEUED_BYTES/(sizeof(Lan::GameAction)+512))
            throw Lan::ProtocolError("Excessive queued plugin commands");
        guest.pendingPluginCommands.push_back(action);
    } else if (action.kind == Lan::ActionKind::OpenWindow) {
        if (!guest.loading && !guest.dead && !guest.sleep && !guest.player.isSpectator()) {
            auto e=guest.player.pluginEvent(MC_USE_PRE);e.item=static_cast<uint16_t>(guest.player.activeItem().id);
            e.x=action.position.x;e.y=action.position.y;e.z=action.position.z;
            e.block=static_cast<uint16_t>(runtime.world.getBlock(e.x,e.y,e.z));
            if(!InventoryController::canOpen(guest.player,runtime,action.windowKind,action.position))return;
            const bool use=action.windowKind!=InventoryWindowKind::Player;
            if(use&&!Plugins::dispatch(e))return;
            if(!guest.window.open(guest.player, runtime,action.windowKind,action.position))return;
            if(use){e.kind=MC_USE_POST;e.cancelled=0;Plugins::dispatch(e);}
        }
    } else if (action.kind == Lan::ActionKind::CloseWindow) {
        if (action.window == guest.window.id()) guest.window.close(guest.player, runtime);
    } else if (action.kind == Lan::ActionKind::Inventory) {
        if (action.window != guest.window.id() || guest.loading || guest.dead) return;
        auto inventory = action.inventory; inventory.sequence = action.sequence;
        guest.window.apply(guest.player, runtime, std::move(inventory));
    } else if (action.kind == Lan::ActionKind::Trade) {
        if (guest.loading || guest.dead || guest.sleep || guest.player.isSpectator() || action.inventory.argument >= 5) return;
        const auto snapshot = guest.window.snapshot(guest.player, runtime);
        const auto* entity = runtime.entities.entityById(action.target);
        if (!entity || action.inventory.revision != snapshot.revision ||
            action.inventory.containerRevision != villagerQuoteRevision(entity->villager) ||
            !runtime.entities.villagerUsable(action.target, guest.player.getEyePosition(), guest.player.getForward(), 3.0f)) return;
        (void)runtime.entities.tradeWith(action.target, static_cast<uint8_t>(action.inventory.argument), guest.player.inventory(), &guest.player);
        guest.lastEntitiesSent = -1;
    } else if (action.kind == Lan::ActionKind::Respawn) {
        if (guest.dead) travelLanPlayer(guest, deathDimension(guest.profile.dimension), true);
    } else if (action.kind == Lan::ActionKind::SleepChoice) {
        if ((guest.sleep != 1 && guest.sleep != 2) || action.inventory.argument > 2) return;
        const auto choice = static_cast<SleepAction>(action.inventory.argument);
        if (choice == SleepAction::BedTravel) {
            const auto entry=Plugins::content().extensions.bedTravel.find(action.command);
            if(entry==Plugins::content().extensions.bedTravel.end()||entry->second.source!=static_cast<uint32_t>(guest.profile.dimension)||!Plugins::validDimension(entry->second.target))return;
            travelLanPlayer(guest,static_cast<DimensionId>(entry->second.target));
        }
        else if (choice == SleepAction::SleepUntilMorning) {
            guest.wantsMorning = true;
            (void)trySkipLanNight(guest.profile.dimension);
        } else finishLanSleep(guest);
    } else if (action.kind == Lan::ActionKind::PickBlock) {
        if (guest.dead || guest.loading || guest.player.isSpectator()) return;
        const auto hit = runtime.world.raycast(guest.player.getEyePosition(), guest.player.getForward(), Config::REACH_DISTANCE);
        if (!hit) return;
        const ItemId item = itemForBlock(runtime.world.getBlock(hit->blockPos.x, hit->blockPos.y, hit->blockPos.z));
        if (item == ItemId::EMPTY) return;
        auto& items = guest.player.inventory();
        for (size_t i = 0; i < InventoryModel::STORAGE_SIZE; ++i) if (items.slot(i).id == item) {
            if (i < 9) guest.player.setSelectedSlot(static_cast<int>(i));
            else std::swap(items.slot(i), items.slot(static_cast<size_t>(guest.player.selectedSlot())));
            return;
        }
        if (guest.player.gameMode() == GameMode::Creative) {
            InventoryAction grant; grant.operation = InventoryOperation::CreativeGrant;
            grant.slot.index = static_cast<uint8_t>(guest.player.selectedSlot()); grant.argument = static_cast<uint16_t>(item);
            grant.sequence = action.sequence; grant.revision = guest.window.snapshot(guest.player, runtime).revision;
            guest.window.apply(guest.player, runtime, grant);
        }
    }
}

bool GameSession::sendPluginCommand(const std::string& command) {
    if(!lanJoining) {
        if(!Plugins::commandDispatcher())return false;
        // Like built-in console commands, local plugin commands return a
        // synchronous result and can only observe a committed world.
        finishPendingTick();
        if(!Plugins::runtimeFault().empty())return true;
        const Plugins::ActorScope actor(pluginContext());
        const bool accepted=Plugins::commandDispatcher()(command);
        if(accepted && services.flushPluginOperations && Plugins::runtimeFault().empty())
            services.flushPluginOperations();
        return accepted;
    }
    if(!lanWorldReady()||lanClient.state()!=Lan::Client::State::Connected||command.empty()||command.size()>512||command.front()!='/')return false;
    try{Lan::Writer validate;validate.text(command,512);}catch(const Lan::ProtocolError&){return false;}
    Lan::GameAction action;action.kind=Lan::ActionKind::PluginCommand;action.command=command;return queueReplicaAction(std::move(action));
}
