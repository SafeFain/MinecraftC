#pragma once

#include "core/RuntimeClock.h"
#include "ui/Menu.h"

#include <glm/vec3.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class AudioSystem;
struct ClientSettings;
class GameSession;
class GameScenePresenter;
class GameUiController;
class Window;
struct CommandError;
namespace platform { class Clipboard; }
enum class ItemId : std::uint16_t;
struct ItemStack;

// Owns the application state machine (GameState) and every transition between
// game states plus the UI/session actions those transitions perform: starting
// and leaving worlds, pause/resume, respawn, inventory and command console,
// creative item grants and item dropping. All collaborators are injected as
// references (app-layer component pattern), so it is directly testable
// without a renderer.

class GameFlowController {
public:
    GameFlowController(GameSession& session, GameUiController& ui,
                       GameScenePresenter& scene, AudioSystem& audio,
                       Window& window, RuntimeClock& clock,
                       ClientSettings& settings, platform::Clipboard& clipboard);

    GameState state() const { return m_state; }

    // State transitions
    void startGame(const std::string& worldId, bool newWorld);
    bool joinLanGame(const std::string& address, uint16_t port);
    void onWorldChanged();
    void completeLoading();
    void beginDimensionLoading();
    void pause();
    void resume();
    void backToMainMenu();
    void abortPluginSession(const std::string& error);
    void respawnPlayer();

    // UI transitions
    void openSubmenu(std::unique_ptr<Menu> submenu);
    void closeSubmenu();
    void openInventory();
    void enterInventory(bool creativeCatalog);
    void openCraftingTable(glm::ivec3 position);
    void closeInventory();
    void openCommandInput(const std::string& initialText = {});
    void closeCommandInput();
    void executeCommand();
    void openPlayerInventoryView();
    void giveCreativeItem(ItemId id, int hotbarSlot = -1);
    void dropSelectedItem(bool entireStack = false);
    void dropInventoryItem(ItemStack stack);
    void pickBlock();
    void swapOffhand();
    bool playerInventoryViewOpen() const;

    // Command console feedback
    void showCommandMessage(const std::string& message);
    void showCommandError(const std::string& submitted,
                          const CommandError& error);

    // Persistence and menus
    void saveCurrentWorld();
    void showMainMenu();

private:
    GameState m_state = GameState::MainMenu;
    std::vector<std::unique_ptr<Menu>> m_parentMenus;
    GameSession& m_session;
    GameUiController& m_ui;
    GameScenePresenter& m_scene;
    AudioSystem& m_audio;
    Window& m_window;
    RuntimeClock& m_clock;
    ClientSettings& m_settings;
    platform::Clipboard& m_clipboard;
};
