#include "plugins/Runtime.h"
#include "app/GameFlowController.h"
#include "app/GameScenePresenter.h"
#include "app/GameSession.h"
#include "app/GameUiController.h"
#include "audio/AudioSystem.h"
#if !defined(MINECRAFTC_USE_NAMED_MODULES)
#include "core/Window.h"
#endif
#include "game/ClientSettings.h"
#include "game/Command.h"
#include "core/Clipboard.h"
#include "player/Player.h"
#include "ui/Menu.h"
#include "debug/Log.h"
#include "Config.h"

#include <glm/glm.hpp>
#include <utility>

#if defined(MINECRAFTC_USE_NAMED_MODULES)
import minecraftc.core.window;
#endif

GameFlowController::GameFlowController(
    GameSession& session, GameUiController& ui, GameScenePresenter& scene,
    AudioSystem& audio, Window& window, RuntimeClock& clock,
    ClientSettings& settings, platform::Clipboard& clipboard)
    : m_session(session), m_ui(ui), m_scene(scene), m_audio(audio),
      m_window(window), m_clock(clock), m_settings(settings),
      m_clipboard(clipboard) {
    m_ui.survivalInventory.setInventoryCommands(&session);
    m_ui.containerScreen.setInventoryCommands(&session);
}

void GameFlowController::startGame(const std::string& worldId, bool newWorld) {
    saveCurrentWorld();
    const GameMode mode = m_session.startWorld(
        worldId, newWorld, m_clock.now());
    m_audio.setMusicDimension(m_session.activeDimension());

    m_state = GameState::LoadingWorld;
    m_ui.hotbar.setInventory(mode == GameMode::Spectator
        ? nullptr : &m_session.inventory());
    m_ui.survivalInventory.setCreativeAccess(mode == GameMode::Creative);
    m_audio.stopRain();
    m_scene.resetForWorld(m_session.playerState().getPosition());
    m_session.setLocalControl(false);
    m_window.setCursorLocked(false);
    m_parentMenus.clear();
    m_ui.activeMenu.reset();
    m_ui.commandOpen = false;
    m_ui.commandInput.setText({});
    m_ui.clearChat();
    m_ui.chatVisibleSeconds = 0.0f;
    LOG_INFO((newWorld ? "Pregenerating new world around spawn"
                       : "Loading existing world around saved position")
             << " at render distance " << Config::RENDER_DISTANCE);
}

void GameFlowController::completeLoading() {
    if (!m_session.joiningLan() && m_session.randomTickSpeed()>Config::RANDOM_TICK_SPEED_LIMIT)
        showCommandMessage(m_ui.localization.format("message.random_tick_effective",{
            std::to_string(m_session.randomTickSpeed()),std::to_string(Config::RANDOM_TICK_SPEED_LIMIT)}));
    m_state = GameState::Playing;
    m_session.setLocalControl(true);
    m_window.setCursorLocked(true);
}

void GameFlowController::onWorldChanged() {
    // LAN authority and deferred anchor respawns can both arrive mid-load.
    if (m_state == GameState::LoadingWorld)
        m_audio.setMusicDimension(m_session.activeDimension());
    else
        beginDimensionLoading();
}

void GameFlowController::beginDimensionLoading() {
    m_audio.setMusicDimension(m_session.activeDimension());
    m_state = GameState::LoadingWorld;
    m_session.setLocalControl(false);
    m_window.setCursorLocked(false);
    m_parentMenus.clear();
    m_ui.activeMenu.reset();
    m_ui.commandOpen = false;
    m_ui.commandInput.setText({});
    m_scene.resetForWorld(m_session.playerState().getPosition());
    m_audio.stopRain();
}

void GameFlowController::pause() {
    m_audio.setPaused(true);
    m_state = GameState::Paused;
    m_session.setLocalControl(false);
    m_window.setCursorLocked(false);
    m_ui.activeMenu = std::make_unique<PauseMenu>(
        m_ui.menuCallbacks, m_ui.localization);
}

void GameFlowController::resume() {
    m_audio.setPaused(false);
    m_state = GameState::Playing;
    m_session.setLocalControl(true);
    m_window.setCursorLocked(true);
    m_parentMenus.clear();
    m_ui.activeMenu.reset();
}

void GameFlowController::backToMainMenu() {
    saveCurrentWorld();
    m_session.leaveWorld();
    m_audio.stopRain();
    m_audio.setPaused(false);
    m_state = GameState::MainMenu;
    m_session.setLocalControl(false);
    m_window.setCursorLocked(false);
    showMainMenu();
}

void GameFlowController::abortPluginSession(const std::string& error) {
    m_session.abortPluginWorld();m_audio.stopRain();m_audio.setPaused(false);
    m_state=GameState::MainMenu;m_session.setLocalControl(false);
    m_window.setCursorLocked(false);showMainMenu();showCommandMessage(error);
}

void GameFlowController::respawnPlayer() {
    m_session.respawn(m_clock.now());
    const bool loading=m_session.worldLoadingPending();
    if (loading) beginDimensionLoading();
    m_scene.resetPlayerFeedback(m_session.playerState().getPosition());
    if (!loading) { m_session.setLocalControl(true); m_window.setCursorLocked(true); }
}

void GameFlowController::openInventory() {
    if (m_session.playerState().isSpectator()) return;
    m_session.openInventoryWindow(InventoryWindowKind::Player);
    m_ui.survivalInventory.setCraftingTable(false);
    enterInventory(m_session.playerState().gameMode() == GameMode::Creative);
}

void GameFlowController::openCraftingTable(glm::ivec3 position) {
    if (m_session.playerState().isSpectator()) return;
    m_session.openInventoryWindow(InventoryWindowKind::CraftingTable, position);
    m_ui.survivalInventory.setCraftingTable(true);
    enterInventory(false);
}

void GameFlowController::enterInventory(bool creativeCatalog) {
    m_session.cancelBowCharge();
    m_ui.survivalInventory.setCreativeAccess(m_session.playerState().gameMode() == GameMode::Creative);
    m_ui.openInventory(creativeCatalog);
    m_session.setLocalControl(false);
    m_window.setCursorLocked(false);
}

void GameFlowController::closeInventory() {
    const bool closeWindow = m_ui.tradeOpen || (!m_ui.containerOpen && !playerInventoryViewOpen());
    if (m_ui.tradeOpen) {
        m_ui.tradeScreen.close();
    } else if (m_ui.containerOpen) {
        m_ui.containerScreen.close([this](ItemStack stack) {
            m_session.dropContainerRemainder(stack);
        });
    } else if (playerInventoryViewOpen()) m_ui.survivalInventory.onClose();
    m_ui.survivalInventory.setCraftingTable(false);
    m_ui.containerOpen = false;
    m_ui.tradeOpen = false;
    m_ui.inventoryOpen = false;
    if (closeWindow) m_session.closeInventoryWindow();
    m_session.setLocalControl(true);
    m_window.setCursorLocked(true);
}

void GameFlowController::openCommandInput(const std::string& initialText) {
    m_ui.openCommand();
    m_ui.commandInput.setText(initialText);
    m_session.setLocalControl(false);
    m_window.setCursorLocked(false);
}

void GameFlowController::closeCommandInput() {
    m_ui.closeCommand();
    if (m_state == GameState::Playing) { m_session.setLocalControl(true); m_window.setCursorLocked(true); }
}

void GameFlowController::executeCommand() {
    const std::string submitted = m_ui.commandInput.text();
    m_ui.rememberInput();
    closeCommandInput();
    if (submitted.empty()) return;
    if (submitted.front() != '/') {
        if (m_session.hostingLan() || m_session.joiningLan()) {
            if (!m_session.sendLanChat(submitted)) showCommandMessage(m_ui.localization.text("lan.chat_failed"));
        } else showCommandMessage(m_ui.localization.format("message.chat_self", {submitted}));
        return;
    }

    const auto commandName=submitted.substr(0,submitted.find(' '));
    if(m_session.joiningLan() && commandName.find(':')!=std::string::npos){if(!m_session.sendPluginCommand(submitted))showCommandMessage(m_ui.localization.text("lan.chat_failed"));return;}
    if(!m_session.joiningLan() && m_session.sendPluginCommand(submitted))return;
    const CommandParseResult result = parseCommand(submitted);
    if (result.error) {
        showCommandError(submitted, *result.error);
        return;
    }
    const GameSession::CommandResult execution =
        m_session.executeCommand(*result.command, m_ui.localization,
                                 m_clock.now());
    if (execution.gameModeChanged) {
        const GameMode mode = *execution.gameModeChanged;
        m_ui.hotbar.setInventory(mode == GameMode::Spectator
            ? nullptr : &m_session.inventory());
        m_ui.survivalInventory.setCreativeAccess(
            mode == GameMode::Creative);
    }
    for (const std::string& message : execution.messages)
        showCommandMessage(message);
    if (execution.teleported) {
        m_audio.setMusicDimension(m_session.activeDimension());
        m_state = GameState::LoadingWorld;
        m_session.setLocalControl(false);
        m_window.setCursorLocked(false);
        m_scene.resetForWorld(m_session.playerState().getPosition());
    }
}

void GameFlowController::openPlayerInventoryView() {
    if (m_session.playerState().gameMode() != GameMode::Creative) return;
    m_ui.openPlayerInventoryTab();
    m_session.openInventoryWindow(InventoryWindowKind::Player);
}

void GameFlowController::giveCreativeItem(ItemId id, int hotbarSlot) {
    if (hotbarSlot < 0 || hotbarSlot >= static_cast<int>(InventoryModel::HOTBAR_SIZE))
        hotbarSlot = m_ui.hotbar.getSelectedSlot();
    m_session.giveCreativeItem(id, hotbarSlot, id == ItemId::ENCHANTED_BOOK ? m_ui.inventory.hoveredEnchantment() : EnchantmentId::Count);
    m_ui.itemNameSeconds = 2.0f;
}

void GameFlowController::dropSelectedItem(bool entireStack) {
    m_session.dropSelectedItem(m_ui.hotbar.getSelectedSlot(), entireStack);
}

void GameFlowController::dropInventoryItem(ItemStack dropped) {
    m_session.dropInventoryItem(dropped);
}

void GameFlowController::pickBlock() {
    const auto result = m_session.pickBlock(m_ui.hotbar.getSelectedSlot());
    if (!result) return;
    m_ui.hotbar.selectSlot(result->slot);
    if (result->itemChanged) m_ui.itemNameSeconds = 2.0f;
}

void GameFlowController::swapOffhand() {
    if (m_session.playerState().isSpectator()) return;
    m_session.swapOffhand(m_ui.hotbar.getSelectedSlot());
    m_ui.itemNameSeconds = 2.0f;
}

bool GameFlowController::playerInventoryViewOpen() const {
    return m_ui.playerInventoryViewOpen(m_session.playerState());
}

void GameFlowController::showCommandMessage(const std::string& message) {
    m_ui.showMessage(message);
}

void GameFlowController::showCommandError(const std::string& submitted,
                                          const CommandError& error) {
    const std::string column = std::to_string(error.position + 1);
    showCommandMessage(error.kind == CommandErrorKind::UnknownCommand
        ? m_ui.localization.format("message.command_unknown", {column})
        : m_ui.localization.format("message.command_error", {column, error.expected}));
    showCommandMessage(submitted);
    showCommandMessage(std::string(error.position, ' ') + "^");
}

void GameFlowController::saveCurrentWorld() {
    m_session.saveNow([this] {
        showCommandMessage(m_ui.localization.text("message.save_log"));
    });
}

void GameFlowController::openSubmenu(std::unique_ptr<Menu> submenu) {
    // Keep the parent and its inspected world list alive across menu-only trips.
    m_ui.activeMenu->onPointerCancel();
    m_parentMenus.push_back(std::move(m_ui.activeMenu));
    m_ui.activeMenu = std::move(submenu);
}

void GameFlowController::closeSubmenu() {
    if (m_parentMenus.empty()) return;
    m_ui.activeMenu = std::move(m_parentMenus.back());
    m_parentMenus.pop_back();
    m_ui.activeMenu->resumeFromSubmenu(m_ui.mouseScreenX, m_ui.mouseScreenY);
}

void GameFlowController::showMainMenu() {
    m_parentMenus.clear();
    m_audio.setMusicDimension(std::nullopt);
    m_ui.activeMenu = std::make_unique<MainMenu>(
        m_ui.menuCallbacks, m_session.listWorlds(), m_settings,
        m_ui.localization, &m_clipboard);
}

bool GameFlowController::joinLanGame(const std::string& address, uint16_t port) {
    if (!m_session.joinLanRoom(address, port, RuntimeClock::seconds(m_clock.now()))) return false;
    m_parentMenus.clear();
    m_state = GameState::LoadingWorld; m_ui.activeMenu.reset();
    m_ui.inventoryOpen = m_ui.tradeOpen = m_ui.containerOpen = false;
    m_ui.commandOpen = false; m_ui.hotbar.setInventory(&m_session.inventory());
    m_session.setLocalControl(false);
    m_window.setCursorLocked(false); m_audio.stopRain(); m_audio.setPaused(false);
    m_scene.resetForWorld(m_session.playerState().getPosition()); return true;
}
