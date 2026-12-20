#pragma once

#include <array>
#include <vector>

#include "game/InventoryModel.h"
#include "game/InventoryCommands.h"
#include "core/InputCodes.h"
#include "ui/UILayout.h"

class UIRenderer;
struct CraftingRecipe;

class SurvivalInventoryScreen {
public:
    explicit SurvivalInventoryScreen(InventoryModel& inventory)
        : m_inventory(inventory) {}

    void render(UIRenderer& ui, int screenWidth, int screenHeight,
                int mouseX, int mouseY);
    void onMouseButton(int button, ButtonAction action, int mouseX, int mouseY, int mods = 0);
    void onMouseMove(int mouseX, int mouseY);
    void onPointerCancel();
    void onGamepadNavigate(int dx, int dy);
    void onGamepadAction(int action);
    bool swapHoveredWithHotbar(int hotbarSlot);
    bool swapHoveredWithOffhand();
    ItemStack dropHovered(bool entireStack);
    void onClose();
    void setCraftingTable(bool enabled);
    bool craftingTable() const { return m_craftingTable; }
    bool canOpenCatalog() const { return m_creativeAccess && !m_craftingTable; }
    void setCreativeAccess(bool enabled) { m_creativeAccess = enabled; }
    bool creativeAccess() const { return m_creativeAccess; }
    bool creativeCatalogButtonContains(int x, int y) const;

void setInventoryCommands(IInventoryCommands* commands) { m_commands = commands; }

private:
    IInventoryCommands* m_commands = nullptr;
    bool commandsEnabled() const { return m_commands && m_commands->usesInventoryCommands(); }
    void syncCommands();
    std::optional<InventorySlot> logicalSlot(const ItemStack* stack) const;
    bool command(InventoryOperation operation, ItemStack* stack, uint16_t argument = 0, bool alternate = false);
    void gesture(InventoryOperation operation, const std::vector<ItemStack*>& targets, bool alternate = false);
    struct Rect { float x = 0, y = 0, w = 44, h = 44; };

    InventoryModel& m_inventory;
    std::array<ItemStack, 9> m_crafting{};
    ItemStack m_cursor;
    std::array<Rect, InventoryModel::STORAGE_SIZE> m_inventoryRects{};
    std::array<Rect, 9> m_craftingRects{};
    std::array<Rect, InventoryModel::ARMOR_SIZE> m_armorRects{};
    Rect m_offhandRect{};
    Rect m_outputRect{};
    Rect m_creativeCatalogRect{};
    std::array<Rect, 6> m_recipeRects{};
    Rect m_previousRecipePageRect{};
    Rect m_nextRecipePageRect{};
    std::vector<const CraftingRecipe*> m_availableRecipes;
    size_t m_recipePage = 0;
    bool m_craftingTable = false;
    bool m_creativeAccess = false;
    bool m_pointerPressed = false;
    int m_pressedButton = -1;
    int m_pressX = 0;
    int m_pressY = 0;
    int m_pressMods = 0;
    double m_lastClickSeconds = -1.0;
    std::vector<ItemStack*> m_dragTargets;
    bool m_cursorHeldAtPress = false;
    int m_focusX = 0, m_focusY = 0;
    int m_focusIndex = 0;
    bool m_gamepadFocus = false;
    std::array<UiFeedback, 64> m_slotFeedback{};
    std::vector<Rect> focusRects() const;
    void updateFocusPosition();
    int m_pointerX = 0, m_pointerY = 0;

    float m_layoutScale = 1.0f;
    bool m_portraitLayout = false;
    Rect m_panelRect{};
    void layout(int screenWidth, int screenHeight);
    ItemStack craftingOutput() const;
    void takeCraftingOutput();
    void clickStack(ItemStack& stack, bool rightClick);
    void performClick(int button, int mouseX, int mouseY);
    void quickMove(int mouseX, int mouseY);
    void refreshAvailableRecipes();
    const CraftingRecipe* visibleRecipe(size_t slot) const;
    ItemStack* hoveredStack(int mouseX, int mouseY);
    static bool contains(const Rect& rect, int x, int y);
    static void drawStack(UIRenderer& ui, const Rect& rect,
                          const ItemStack& stack, bool hovered, bool selected = false, UiFeedback* feedback = nullptr);
    static bool acceptsArmor(size_t slot, ItemId item);
};
