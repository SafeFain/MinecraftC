#pragma once

#include "game/InventoryCommands.h"

class Player;
class IActorWorld;
struct DimensionSimulation;

// One authoritative window per player. World and actor are borrowed per call
// so a closed window never keeps references across travel.
class InventoryController {
public:
    static bool canOpen(const Player&, DimensionSimulation&, InventoryWindowKind, glm::ivec3);
    bool open(Player&, DimensionSimulation&, InventoryWindowKind, glm::ivec3 = {});
    void close(Player&, DimensionSimulation&);
    void disconnect(Player&, DimensionSimulation&);
    InventoryWindowView snapshot(Player&, DimensionSimulation&);
    bool apply(Player&, DimensionSimulation&, InventoryAction);
    bool submit(Player&, DimensionSimulation&, InventoryAction);
    BlockEntity* containerAt(IActorWorld&, const glm::ivec3&);

    uint64_t id() const { return view.id; }
    InventoryWindowKind kind() const { return view.kind; }
    const ItemStack& cursor() const { return transaction.cursor(); }
    const auto& crafting() const { return transaction.crafting(); }
    std::array<ItemStack, 2> inputs() const;
    void restore(ItemStack cursor, const std::array<ItemStack, 9>& crafting,
                 const std::array<ItemStack, 2>& inputs);

private:
    // Legacy screen pointer targets a local snapshot. Edits go through submit().
    std::optional<BlockEntity> preview;
    InventoryTransaction transaction;
    InventoryWindowView view;
    uint64_t sequence = 0;
};
