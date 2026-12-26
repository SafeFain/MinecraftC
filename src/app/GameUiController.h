#pragma once

#include "core/TextEditBuffer.h"
#include "core/Touch.h"
#include "game/Command.h"
#include "game/Localization.h"
#include "ui/ContainerScreen.h"
#include "ui/Hotbar.h"
#include "ui/Inventory.h"
#include "ui/Menu.h"
#include "ui/SurvivalInventory.h"
#include "ui/VillagerTradeScreen.h"
#include "ui/UIRenderer.h"

#include <deque>
#include <memory>
#include <string>
#include <vector>

class IGameRenderer;
class ApplicationInputController;
struct ClientSettings;
class GameSession;
class Player;
class InventoryModel;
class Window;
namespace platform { class Clipboard; }

class GameUiController {
public:
    GameUiController(InventoryModel& inventory, platform::Clipboard& clipboard);

    bool lanCancelContains(double x, double y) const {
        return lanCancelRect.z > 0 && x >= lanCancelRect.x && y >= lanCancelRect.y &&
            x <= lanCancelRect.x + lanCancelRect.z && y <= lanCancelRect.y + lanCancelRect.w;
    }
    glm::vec4 lanCancelRect{0};
    std::function<void(UIRenderer&,int,int)> performanceHud;
    std::function<void()> stopBenchmark;
    void tick(float dt);
    void showMessage(const std::string& message);
    void openCommand();
    void rememberInput();
    void recallInput(int direction);
    void clearChat();
    void scrollChat(int lines);
    bool chatClick(float x,float y);
    bool chatScrollAt(float x,float y,int lines);
    void chatTouch(const TouchEvent& event, glm::vec2 position);
    size_t unreadMessages = 0;
    void openInventory(bool creativeCatalog);
    void openCreativeCatalog();
    void openPlayerInventoryTab();
    void closeCommand();
    bool completeCommand(bool reverse = false);
    void resetCommandCompletion();
    bool playerInventoryViewOpen(const Player& player) const;
    // Window-coordinate → UI-coordinate conversion; owns mouseScreenX/Y and
    // guiScale, so the conversion lives here with the state it writes.
    void updateMouseScreenPosition(Window& window);
    glm::vec2 touchToUi(Window& window, double x, double y) const;
    void updateTextInputArea(Window& window, const ClientSettings& settings,
                             const ApplicationInputController& inputs);
    void render(const GameSession& session, const ClientSettings& settings,
                ApplicationInputController& inputs, Window& window,
                GameState state, bool showCrosshair);

    Localization localization;
    UIRenderer renderer;
    std::unique_ptr<Menu> activeMenu;
    MenuCallbacks menuCallbacks;
    Hotbar hotbar;
    CreativeInventory inventory;
    SurvivalInventoryScreen survivalInventory;
    ContainerScreen containerScreen;
    VillagerTradeScreen tradeScreen;
    bool containerOpen = false;
    bool tradeOpen = false;
    bool inventoryOpen = false;
    bool creativeCatalogOpen = true;
    double mouseScreenX = 0.0;
    double mouseScreenY = 0.0;
    bool commandOpen = false;
    TextEditBuffer commandInput;
    std::deque<std::string> chatHistory;
    float chatVisibleSeconds = 0.0f;
    int guiScale = 1;
    int lastHudSlot = -1;
    float itemNameSeconds = 0.0f;
    float hudTime = 0.0f;

private:
    struct CommandCompletionState {
        std::string baseText;
        std::vector<CommandSuggestion> suggestions;
        size_t index = 0;
        bool active = false;
    };

    std::deque<std::string> sent;
    size_t historyIndex = 0;
    TextEditBuffer draft;
    struct ChatRow { size_t message, offset; std::string text; };
    std::vector<ChatRow> rows;
    size_t firstMessage = 0, anchorMessage = 0, anchorOffset = 0;
    int rowCapacity = 0, wrapWidth = 0;
    size_t wrappedCount = 0;
    bool reading = false;
    glm::vec4 historyRect{}, unreadRect{}, choicesRect{};
    bool choicesDirty = true;
    int firstChoice = 0;
    std::vector<CommandSuggestion> choices;
    std::string choiceText;
    size_t choiceCursor = 0;
    TouchContactId chatFinger{};
    glm::vec2 dragStart{};
    bool dragging = false, moved = false;
    int bottomRow() const;
    void renderChat(int width,int height,bool touch,float bottom);
    void applyChoice(const std::string& base,const CommandSuggestion& suggestion);
    UiTransition inventoryFade;
    CommandCompletionState commandCompletion;
    std::vector<std::string> commandInputLines(int uiWidth, bool touchTabVisible);
    void renderSurvivalHud(const Player& player, int screenWidth, bool compact);
    void renderSelectedItemName(const Player& player, int screenWidth);
    void renderCrosshairAndMiningProgress(const Player& player,
                                          int screenWidth, int screenHeight);
    void renderAttackIndicator(const Player& player,
                               AttackIndicator mode,
                               int screenWidth, int screenHeight);
};
