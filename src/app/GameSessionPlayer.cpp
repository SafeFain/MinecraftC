#include "app/GameSession.h"

#include "Config.h"
#include "game/InventoryInteraction.h"
#include "game/Item.h"

#include <algorithm>
#include <utility>

void GameSession::cancelBowCharge() {
    player.cancelBowCharge();
    if (lanJoining && (replicaInput.buttons & (Lan::InputButtons::Attack | Lan::InputButtons::Use))) {
        replicaInput.buttons &= ~(Lan::InputButtons::Attack | Lan::InputButtons::Use);
        sendReplicaInput(true);
    }
}
void GameSession::handleMouseDelta(
    float dx, float dy, float sensitivity, bool invertY) {
    if (lanJoining) {
        player.handleMouseDelta(dx,dy,sensitivity,invertY);
        return;
    }
    if (!player.isMouseLocked()) return;
    auto angles=cameraAngles();
    angles.x-=dx*sensitivity;
    angles.y=std::clamp(angles.y+dy*sensitivity*(invertY?1.f:-1.f),-89.9f,89.9f);
    if (!std::isfinite(angles.x) || !std::isfinite(angles.y)) return;
    coordinator.preview=angles;
    auto& input=coordinator.actions;
    if (!input.empty() && input.back().kind==LocalAction::Kind::Look)
        input.back().angles=angles;
    else input.push_back({LocalAction::Kind::Look,angles});
}

glm::vec2 GameSession::cameraAngles() const {
    return coordinator.preview.value_or(glm::vec2(player.getYaw(),player.getPitch()));
}

void GameSession::queueGameplayAction(bool use,ButtonAction action) {
    if (lanJoining) {
        handleMouseButton(use?MouseButton::Right:MouseButton::Left,action);
        return;
    }
    coordinator.actions.push_back({use?LocalAction::Kind::Use:LocalAction::Kind::Attack,{},0,action});
}

void GameSession::queueSlot(int slot) {
    if (lanJoining) setSelectedSlot(slot);
    else coordinator.actions.push_back({LocalAction::Kind::Slot,{},slot});
}

void GameSession::applyLocalInput(const Feedback& feedback) {
    // Swap before invoking callbacks. Input generated while dispatching is
    // eligible only for the next tick, even when this frame catches up.
    auto actions=std::exchange(coordinator.actions,{});
    coordinator.preview.reset();
    for(const auto& input:actions) {
        if(input.kind==LocalAction::Kind::Look)
            player.setOrientation(input.angles.x,input.angles.y);
        else if(input.kind==LocalAction::Kind::Slot)
            setSelectedSlot(input.slot);
        else {
            const bool use=input.kind==LocalAction::Kind::Use;
            if(feedback.gameplayAction) feedback.gameplayAction(use,input.action);
            else handleMouseButton(use?MouseButton::Right:MouseButton::Left,input.action);
        }
    }
}
void GameSession::setLocalControl(bool enabled) {
    player.setMouseLocked(enabled);
    if (!enabled && !lanJoining) {
        coordinator.hasMovement=false;
        coordinator.movement={};
    }
    if (!enabled && lanJoining) { replicaInput.forward = replicaInput.strafe = 0; replicaInput.buttons = 0; }
}
void GameSession::handleMovement(const InputState& input, float dt) {
    if (!lanJoining) {
        coordinator.movement.accumulate(input);
        coordinator.hasMovement = true;
        return;
    }
    if (!playerDead) player.handleMovement(input, dt);
    if (lanJoining) {
        replicaInput.forward = input.value(InputAction::MoveForward) - input.value(InputAction::MoveBackward);
        replicaInput.strafe = input.value(InputAction::MoveRight) - input.value(InputAction::MoveLeft);
        replicaInput.buttons &= Lan::InputButtons::Attack | Lan::InputButtons::Use;
        if (input.held(InputAction::Jump)) replicaInput.buttons |= Lan::InputButtons::Jump;
        if (player.sneakInput()) replicaInput.buttons |= Lan::InputButtons::Sneak;
        if (input.held(InputAction::Sprint)) replicaInput.buttons |= Lan::InputButtons::Sprint;
    }
}
FishingEnvironment GameSession::fishingEnvironment() {
    return {
        [this](glm::ivec3 p) -> std::optional<BlockId> {
            return world().getLoadedBlock(p.x,p.y,p.z);
        },
        [this](glm::ivec3 p) { return world().hasSkyAccess(p.x,p.y,p.z); },
        [this](glm::ivec3 p) {
            return weather().raining() &&
                world().precipitationAt(p.x,p.y,p.z) == PrecipitationType::Rain;
        }
    };
}
void GameSession::validateFishingRod() {
    if (!fishing.view().active()) return;
    const auto item = player.activeItem();
    if (playerDead || isSleeping() || player.isSpectator() ||
        player.selectedSlot() != fishingSlot || item.empty() ||
        item.id != ItemId::FISHING_ROD || item.damage != fishingRodDamage)
        fishing.cancel();
}
void GameSession::collectFishingEvents() {
    for (const auto& event : fishing.takeEvents()) {
        if (!event.catchItem.empty()) {
            entities().spawnExperience(player.getPosition()+glm::dvec3(0,.5,0),event.experience);
            const glm::dvec3 delta = player.getPosition() + glm::dvec3(0,.7,0) - event.position;
            const float distance = static_cast<float>(glm::length(delta));
            const float duration = std::clamp(distance / 12.0f, .2f, 1.2f);
            const glm::vec3 velocity = glm::vec3(delta / static_cast<double>(duration)) +
                glm::vec3(0, .5f * 20.0f * duration, 0);
            entities().spawnItem(event.position, event.catchItem, velocity, .15f);
        }
        if (event.wear && player.isSurvival() && fishingSlot >= 0) {
            auto& rod = player.inventory().slot(static_cast<size_t>(fishingSlot));
            if (rod.id == ItemId::FISHING_ROD) {
                EquipmentRules::damage(rod,event.wear,player.m_equipmentRandom);
            }
        }
        fishingFeedback.push_back(event);
    }
}
void GameSession::updateFishing(float dt) {
    validateFishingRod();
    fishing.update(dt,player.getEyePosition(),fishingEnvironment());
    collectFishingEvents();
}
void GameSession::handleMouseButton(int button, ButtonAction action, bool pluginUseApproved) {
    if (lanJoining) {
        const uint8_t flag = button == MouseButton::Left ? Lan::InputButtons::Attack :
            button == MouseButton::Right ? Lan::InputButtons::Use : 0;
        if (action == ButtonAction::Press) replicaInput.buttons |= flag;
        else if (action == ButtonAction::Release) replicaInput.buttons &= ~flag;
        sendReplicaInput(true);
        return;
    }
    const bool use=button==MouseButton::Right&&action==ButtonAction::Press&&!player.isSpectator();
    if(use&&!pluginUseApproved&&!pluginUse())return;
    struct UseEnd { GameSession& session; bool use; ~UseEnd(){if(use)session.pluginUse(true);} } useEnd{*this,use};
    if(use && !playerDead && !isSleeping() && player.tryUseInteractiveBlock())return;
    validateFishingRod();
    if (button == MouseButton::Right && player.activeItem().id == ItemId::FISHING_ROD) {
        if (action == ButtonAction::Press && player.isMouseLocked() &&
            !playerDead && !isSleeping() && !player.isSpectator()) {
            fishing.update(0,player.getEyePosition(),fishingEnvironment());
            fishingSlot = player.selectedSlot();
            fishingRodDamage = player.activeItem().damage;
            fishing.setEnchantments(player.activeItem().enchantment(EnchantmentId::LuckOfTheSea), player.activeItem().enchantment(EnchantmentId::Lure));
            fishing.use(player.getEyePosition(),player.getForward(),player.velocity(),fishingEnvironment());
            player.animateItemUse();
            collectFishingEvents();
        }
        return;
    }
    player.handleMouseButton(button, action);
}
void GameSession::setSelectedSlot(int slot) {
    if (slot >= 0 && slot < 9 && slot != player.selectedSlot()) fishing.cancel();
    player.setSelectedSlot(slot);
}
std::optional<uint64_t> GameSession::useVillagerRay(float reach) {
    return entities().useRay(player.getEyePosition(), player.getForward(), reach);
}
BlockEntity* GameSession::blockEntityAt(const glm::ivec3& position) {
    if (lanJoining) return replicaWindow.container && replicaWindow.position == position ? &*replicaWindow.container : nullptr;
    if (hostWindow.workstation && hostWindowView.kind == InventoryWindowKind::Container && hostWindowView.position == position) return &*hostWindow.workstation;
    return world().getBlockEntity(position);
}
const Entity* GameSession::tradeEntity(uint64_t entityId) const {
    return entities().entityById(entityId);
}
bool GameSession::tradeUsable(uint64_t entityId, const glm::dvec3& eye,
                              const glm::vec3& direction, float reach) const {
    return entities().villagerUsable(entityId, eye, direction, reach);
}
void GameSession::executeTrade(uint64_t entityId, uint8_t offerIndex,
                               InventoryModel& inventory) {
    if (player.isSpectator() || player.survivalStats().dead() || offerIndex >= 5 || &inventory != &player.inventory()) return;
    if (!tradeUsable(entityId, player.getEyePosition(), player.getForward(), 3.0f)) return;
    if (lanJoining) {
        const auto* entity = tradeEntity(entityId);
        if (!entity) return;
        Lan::GameAction action; action.kind = Lan::ActionKind::Trade; action.target = entityId;
        action.inventory.argument = offerIndex;
        action.inventory.containerRevision = villagerQuoteRevision(entity->villager);
        queueReplicaAction(std::move(action));
    } else (void)entities().tradeWith(entityId, offerIndex, inventory, &player);
}
void GameSession::giveCreativeItem(ItemId item, int hotbarSlot, EnchantmentId enchantment) {
    if (usesInventoryCommands()) {
        if (hotbarSlot < 0 || hotbarSlot >= 9) return;
        InventoryAction action; action.operation = InventoryOperation::CreativeGrant; action.slot.index = static_cast<uint8_t>(hotbarSlot);
        action.argument = static_cast<uint16_t>(item); if (item == ItemId::ENCHANTED_BOOK && validEnchantment(enchantment)) action.text = std::string(ENCHANTMENTS[static_cast<size_t>(enchantment)].key); submitInventoryAction(action); return;
    }
    if (hotbarSlot < 0 ||
        hotbarSlot >= static_cast<int>(InventoryModel::HOTBAR_SIZE)) return;
    if (hotbarSlot == fishingSlot) fishing.cancel();
    InventoryInteraction::setCreativeItem(
        player.inventory().slot(static_cast<size_t>(hotbarSlot)), item);
}

void GameSession::dropSelectedItem(int hotbarSlot, bool entireStack) {
    if (usesInventoryCommands()) {
        if (hotbarSlot < 0 || hotbarSlot >= 9) return;
        InventoryAction action; action.operation = InventoryOperation::Drop; action.slot.index = static_cast<uint8_t>(hotbarSlot);
        action.alternate = entireStack; submitInventoryAction(action); return;
    }
    if (player.isSpectator() || hotbarSlot < 0 ||
        hotbarSlot >= static_cast<int>(InventoryModel::HOTBAR_SIZE)) return;
    auto& slot = player.inventory().slot(static_cast<size_t>(hotbarSlot));
    ItemStack dropped = slot;
    if (!entireStack) dropped = InventoryInteraction::takeOne(slot);
    else slot.clear();
    validateFishingRod();
    dropInventoryItem(dropped);
}

void GameSession::dropInventoryItem(ItemStack stack) {
    if (lanJoining || stack.empty()) return;
    const glm::vec3 forward = glm::normalize(player.getForward());
    entities().spawnItem(
        player.getEyePosition() + glm::dvec3(forward) * 0.65,
        stack, forward * 4.5f + glm::vec3(0.0f, 1.5f, 0.0f), 0.8f);
}

std::optional<GameSession::PickBlockResult> GameSession::pickBlock(
    int selectedSlot) {
    if (lanJoining) { Lan::GameAction action; action.kind = Lan::ActionKind::PickBlock; queueReplicaAction(action); return std::nullopt; }
    if (player.isSpectator() || selectedSlot < 0 ||
        selectedSlot >= static_cast<int>(InventoryModel::HOTBAR_SIZE))
        return std::nullopt;
    const auto hit = world().raycast(
        player.getEyePosition(), player.getForward(), Config::REACH_DISTANCE);
    if (!hit) return std::nullopt;
    const ItemId item = itemForBlock(world().getBlock(
        hit->blockPos.x, hit->blockPos.y, hit->blockPos.z));
    if (item == ItemId::EMPTY) return std::nullopt;

    auto& items = player.inventory();
    int source = -1;
    for (size_t i = 0; i < InventoryModel::STORAGE_SIZE; ++i) {
        if (items.slot(i).id == item) { source = static_cast<int>(i); break; }
    }
    if (source >= 0 && source < static_cast<int>(InventoryModel::HOTBAR_SIZE)) {
        player.setSelectedSlot(source);
        return PickBlockResult{source, false};
    }
    if (player.gameMode() == GameMode::Creative) {
        InventoryInteraction::setCreativeItem(
            items.slot(static_cast<size_t>(selectedSlot)), item);
    } else if (source >= 0) {
        std::swap(items.slot(static_cast<size_t>(selectedSlot)),
                  items.slot(static_cast<size_t>(source)));
    }
    player.setSelectedSlot(selectedSlot);
    return PickBlockResult{selectedSlot, true};
}

void GameSession::swapOffhand(int hotbarSlot) {
    if (usesInventoryCommands()) {
        if (hotbarSlot < 0 || hotbarSlot >= 9) return;
        InventoryAction action; action.operation = InventoryOperation::SwapOffhand; action.slot.index = static_cast<uint8_t>(hotbarSlot);
        submitInventoryAction(action); return;
    }
    if (player.isSpectator() || hotbarSlot < 0 ||
        hotbarSlot >= static_cast<int>(InventoryModel::HOTBAR_SIZE)) return;
    auto& items = player.inventory();
    if (hotbarSlot == fishingSlot) fishing.cancel();
    std::swap(items.slot(static_cast<size_t>(hotbarSlot)), items.offhand());
    player.cancelBowCharge();
}

void GameSession::dropContainerRemainder(ItemStack stack) {
    if (!lanJoining && !stack.empty()) entities().spawnItem(
        player.getPosition() + glm::dvec3(0.0, 0.5, 0.0), stack);
}
