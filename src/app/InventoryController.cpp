#include "world/BlockEntityLogic.h"
#include "world/WorldRuntime.h"
#include "game/NetherProgression.h"
#include "app/InventoryController.h"
#include "app/DimensionSimulation.h"
#include "player/Player.h"
#include "game/SurvivalRules.h"
#include "game/EnchantingRules.h"
#include <cmath>
#include <utility>

namespace {
unsigned bookshelves(const IBlockView& world, glm::ivec3 position) {
    unsigned count = 0;
    for (int x = -2; x <= 2; ++x) for (int z = -2; z <= 2; ++z) {
        if (std::abs(x) != 2 && std::abs(z) != 2) continue;
        for (int y = 0; y < 2; ++y) {
            const auto between = position + glm::ivec3(x / 2, y, z / 2);
            const auto shelf = position + glm::ivec3(x, y, z);
            if (world.getLoadedBlock(between.x, between.y, between.z) == BlockId::AIR &&
                world.getLoadedBlock(shelf.x, shelf.y, shelf.z) == BlockId::BOOKSHELF) ++count;
        }
    }
    return std::min(count, 15u);
}
void refreshWorkstation(BlockEntity& station, const Player& owner, unsigned shelves) {
    if (station.type == BlockEntityType::EnchantingTable) {
        const auto offers = EnchantingRules::tableOffers(station.chest[0], shelves, owner.enchantmentSeed);
        for (size_t i = 0; i < 3; ++i) { station.offerRequired[i] = static_cast<uint8_t>(offers[i].requiredLevel); station.offerClue[i] = static_cast<uint8_t>(offers[i].clue); station.offerClueLevel[i] = offers[i].clueLevel;
            station.offerFailure[i] = !offers[i].requiredLevel ? 1 : owner.gameMode() == GameMode::Creative ? 0 :
                owner.experience().level() < static_cast<int>(offers[i].requiredLevel) ? 3 :
                station.chest[1].id != ItemId::LAPIS_LAZULI || station.chest[1].count < i+1 ? 2 : 0;
        }
    } else {
        const auto result = station.type == BlockEntityType::Anvil ?
            EnchantingRules::anvil(station.chest[0], station.chest[1], station.rename, owner.gameMode() == GameMode::Creative) :
            EnchantingRules::grindstone(station.chest[0], station.chest[1]);
        station.output = result.item; station.workCost = result.cost; station.workTooExpensive = result.tooExpensive;
        station.workFailure = station.chest[0].empty() ? 0 : result.item.empty() ? 4 : result.tooExpensive ? 5 :
            owner.gameMode() != GameMode::Creative && owner.experience().level() < static_cast<int>(result.cost) ? 3 : 0;
    }
}

uint64_t fingerprint(const InventoryModel& inventory, const InventoryTransaction& transaction) {
    uint64_t hash = 1469598103934665603ULL;
    const auto value = [&hash](uint64_t n) { for (int i = 0; i < 8; ++i) { hash ^= static_cast<uint8_t>(n); hash *= 1099511628211ULL; n >>= 8; } };
    const auto stack = [&value](ItemStack item) { value(static_cast<uint16_t>(item.id)); value(item.count); value(item.damage); value(item.components.fingerprint()); };
    value(transaction.revision());
    for (auto item : inventory.storage()) stack(item);
    for (auto item : inventory.armor()) stack(item);
    stack(inventory.offhand()); stack(transaction.cursor());
    for (auto item : transaction.crafting()) stack(item);
    return hash;
}
uint64_t fingerprint(const BlockEntity& container) {
    uint64_t hash = 1469598103934665603ULL;
    const auto stack = [&hash](ItemStack item) {
        for (uint64_t n : {uint64_t(static_cast<uint16_t>(item.id)), uint64_t(item.count), uint64_t(item.damage), item.components.fingerprint()}) {
            hash ^= n; hash *= 1099511628211ULL;
        }
    };
    hash ^= static_cast<uint8_t>(container.type);
    for(const auto& xp:container.furnaceExperience) {for(unsigned char c:xp.first){hash^=c;hash*=1099511628211ULL;}hash^=xp.second;hash*=1099511628211ULL;}
    for (auto item : container.chest) stack(item);
    stack(container.input); stack(container.fuel); stack(container.output);
    hash ^= container.workFailure; hash *= 1099511628211ULL;
    for (auto value : container.offerFailure) { hash ^= value; hash *= 1099511628211ULL; }
    hash ^= container.workCost; hash *= 1099511628211ULL;
    for (auto value : container.offerRequired) { hash ^= value; hash *= 1099511628211ULL; }
    if (container.rename) for (unsigned char value : *container.rename) { hash ^= value; hash *= 1099511628211ULL; }
    return hash;
}
bool reachable(const Player& owner, const IActorWorld& world, glm::ivec3 position) {
    const float reach = owner.isSurvival() ? 3.0f : Config::REACH_DISTANCE;
    const auto hit = world.raycast(owner.getEyePosition(), owner.getForward(), reach);
    return hit && hit->blockPos == position;
}
void drops(Player& owner, EntityManager& entities, const std::vector<ItemStack>& items) {
    for (auto item : items) entities.spawnItem(owner.getEyePosition() + glm::dvec3(owner.getForward()) * .65,
        item, owner.getForward() * 4.5f + glm::vec3(0, 1.5f, 0), .8f);
}
}

bool InventoryController::canOpen(const Player& owner,DimensionSimulation& runtime,InventoryWindowKind kind,glm::ivec3 position) {
    if (owner.isSpectator() || owner.survivalStats().dead() || kind == InventoryWindowKind::Closed) return false;
    if (kind != InventoryWindowKind::Player) {
        if (!reachable(owner, runtime.world, position)) return false;
        const auto block = runtime.world.getLoadedBlock(position.x, position.y, position.z);
        if (kind == InventoryWindowKind::CraftingTable && block != BlockId::CRAFTING_TABLE) return false;
        if (kind == InventoryWindowKind::Container) {
            if (!block) return false;
            if (!workstationTypeForBlock(*block)) {
                const auto type = blockEntityTypeForBlock(*block);
                if (!type || !isInventoryContainer(*type) || !std::as_const(runtime.world).getBlockEntity(position)) return false;
            }
        }
    }
    return true;
}
void InventoryController::close(Player& owner, DimensionSimulation& runtime) {
    auto returned = transaction.close(owner.inventory());
    if (owner.survivalStats().dead() && !runtime.world.gameRules().boolean(GameRuleId::KeepInventory)) returned.erase(std::remove_if(returned.begin(),returned.end(),[](const ItemStack& stack) { return stack.enchantment(EnchantmentId::VanishingCurse) != 0; }),returned.end());
    drops(owner, runtime.entities, returned);
    ++view.id; view.kind = InventoryWindowKind::Closed; view.container.reset();
}
bool InventoryController::open(Player& owner, DimensionSimulation& runtime,
                                     InventoryWindowKind kind, glm::ivec3 position) {
    if(!canOpen(owner,runtime,kind,position))return false;
    close(owner, runtime);
    view.kind = kind; view.position = position;
    if (kind == InventoryWindowKind::Container) if (const auto type = workstationTypeForBlock(runtime.world.getBlock(position.x, position.y, position.z))) {
        transaction.workstation.emplace(); transaction.workstation->type = *type;
    }
    if(kind==InventoryWindowKind::Container && runtime.world.getBlock(position.x,position.y,position.z)==BlockId::CHEST)runtime.entities.angerPiglins(glm::dvec3(position));
    owner.cancelBowCharge();
    return true;
}
InventoryWindowView InventoryController::snapshot(Player& owner, DimensionSimulation& runtime) {
    if (view.kind != InventoryWindowKind::Closed &&
        (owner.isSpectator() || owner.survivalStats().dead() ||
         (view.kind != InventoryWindowKind::Player &&
          glm::length(owner.getEyePosition() - (glm::dvec3(view.position) + .5)) > 6)))
        close(owner, runtime);
    if (view.kind == InventoryWindowKind::CraftingTable &&
        runtime.world.getLoadedBlock(view.position.x, view.position.y, view.position.z) != BlockId::CRAFTING_TABLE)
        close(owner, runtime);
    if (view.kind == InventoryWindowKind::Container) {
        const BlockEntity* container = transaction.workstation
            ? &*transaction.workstation : std::as_const(runtime.world).getBlockEntity(view.position);
        if (transaction.workstation) {
            const auto block = runtime.world.getLoadedBlock(view.position.x, view.position.y, view.position.z);
            const auto type = block ? workstationTypeForBlock(*block) : std::nullopt;
            if (!type || *type != transaction.workstation->type) container = nullptr;
            else refreshWorkstation(*transaction.workstation, owner, bookshelves(runtime.world, view.position));
        }
        if (!container || !isInventoryContainer(container->type))
            close(owner, runtime);
        else {
            view.container = *container;
            if (container->type == BlockEntityType::SmithingTable)
                view.container->output = smithingResult(container->chest[0], container->chest[1], container->chest[2]);
            view.containerRevision = fingerprint(*view.container);
        }
    }
    view.revision = fingerprint(owner.inventory(), transaction) ^ (uint64_t(owner.experience().level()) << 32) ^ uint64_t(owner.experience().points()) ^ owner.enchantmentSeed;
    view.cursor = transaction.cursor(); view.crafting = transaction.crafting();
    return view;
}
bool InventoryController::apply(Player& owner, DimensionSimulation& runtime, InventoryAction action) {
    auto current = snapshot(owner, runtime);
    // Storage shortcuts work with no screen; cursor/crafting/container gestures
    // require the matching open window and every supplied revision to agree.
    if (owner.isSpectator() || owner.survivalStats().dead() || action.revision != current.revision) return false;
    if (current.kind == InventoryWindowKind::Closed &&
        action.operation != InventoryOperation::Drop && action.operation != InventoryOperation::SwapOffhand &&
        action.operation != InventoryOperation::CreativeGrant) return false;
    InventoryContext context;
    context.creative = owner.gameMode() == GameMode::Creative;
    context.craftingTable = current.kind == InventoryWindowKind::CraftingTable;
    if (current.kind == InventoryWindowKind::Container) {
        // Work against the window copy until the revision and action have
        // both been accepted. Rejected gestures must not dirty the world.
        context.container = transaction.workstation ? &*transaction.workstation : &current.container.value();
        context.containerRevision = current.containerRevision;
    }
    context.experience = &owner.experience(); context.enchantmentSeed = &owner.enchantmentSeed; context.randomState = &owner.m_equipmentRandom;
    context.bookshelves = bookshelves(runtime.world, current.position);
    action.revision = transaction.revision();
    const auto result = transaction.apply(owner.inventory(), action, context);
    if(result.containerChanged && context.container && !transaction.workstation)
        runtime.world.edits.commitContainer(current.position, std::move(*context.container));
    if(!result.furnaceExperience.empty())runtime.entities.settleFurnaceExperience(owner.getPosition(),result.furnaceExperience);
    if (result.accepted) {
        if (action.operation == InventoryOperation::Enchant) runtime.world.recordWorkstationSound(current.position,0);
        else if (result.anvilUsed) runtime.world.recordWorkstationSound(current.position,1);
        else if (current.container && current.container->type == BlockEntityType::Grindstone && action.slot.area == InventoryArea::Container && action.slot.index == 2) runtime.world.recordWorkstationSound(current.position,2);
    }
    if (result.workstationExperience) runtime.entities.spawnExperience(owner.getPosition(), result.workstationExperience);
    if (result.anvilUsed && owner.isSurvival() && EquipmentRules::random(owner.m_equipmentRandom) % 100 < 12) {
        const auto block = runtime.world.getBlock(current.position.x, current.position.y, current.position.z);
        if (isAnvil(block)) runtime.world.setBlock(current.position.x, current.position.y, current.position.z,
            anvilDamage(block) == 2 ? BlockId::AIR : static_cast<BlockId>(static_cast<uint16_t>(block) + 1));
    }
    drops(owner, runtime.entities, result.drops);
    (void)snapshot(owner, runtime);
    return result.accepted;
}

bool InventoryController::submit(Player& owner, DimensionSimulation& runtime, InventoryAction action) {
    const auto current = snapshot(owner, runtime);
    action.sequence = ++sequence;
    action.revision = current.revision;
    action.containerRevision = current.containerRevision;
    return apply(owner, runtime, std::move(action));
}

void InventoryController::disconnect(Player& owner, DimensionSimulation& runtime) {
    for (const auto& stack : transaction.close(owner.inventory()))
        runtime.entities.spawnItem(owner.getPosition() + glm::dvec3(0, .5, 0), stack);
}

BlockEntity* InventoryController::containerAt(IActorWorld& world, const glm::ivec3& position) {
    if (transaction.workstation && view.kind == InventoryWindowKind::Container && view.position == position)
        return &*transaction.workstation;
    const auto* current = world.getBlockEntity(position);
    if (!current) return nullptr;
    preview = *current;
    return &*preview;
}

std::array<ItemStack, 2> InventoryController::inputs() const {
    if (!transaction.workstation) return transaction.recoveredWorkstationInputs;
    return {transaction.workstation->chest[0], transaction.workstation->chest[1]};
}

void InventoryController::restore(ItemStack held, const std::array<ItemStack, 9>& grid,
                                  const std::array<ItemStack, 2>& recovered) {
    *this = {};
    transaction.restoreHeld(held, grid);
    transaction.recoveredWorkstationInputs = recovered;
}
