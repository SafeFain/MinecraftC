#include "world/BlockEntityLogic.h"
#include "app/ApplicationInputRouter.h"
#include "app/ApplicationInputController.h"
#include "app/GameFlowController.h"
#include "app/GameScenePresenter.h"
#include "app/GameSession.h"
#include "app/GameUiController.h"
#include "core/Window.h"
#include "core/GamepadManager.h"
#include "game/ClientSettings.h"
#include "core/Utf8.h"
#include "player/Player.h"
#include "ui/Menu.h"
#include "ui/SettingsMenu.h"
#include "Config.h"

#include <algorithm>
#include <cmath>

ApplicationInputRouter::ApplicationInputRouter(
    Window& window, GameUiController& ui, GameSession& session,
    ApplicationInputController& inputs, GameScenePresenter& scene,
    ClientSettings& settings, GameFlowController& flow, RuntimeClock& clock)
    : m_window(window), m_ui(ui), m_session(session), m_inputs(inputs),
      m_scene(scene), m_settings(settings), m_flow(flow), m_clock(clock) {}

void ApplicationInputRouter::bind() {
    m_inputs.bind(m_window, m_settings, {
        [this](int key, int scancode, ButtonAction action, int mods) {
            handleKeyEvent(key, scancode, action, mods);
        },
        [this](std::string_view text) { handleTextEvent(text); },
        [this](int button, ButtonAction action, int mods) {
            handleMouseButtonEvent(button, action, mods);
        },
        [this](double xoffset, double yoffset) {
            handleScrollEvent(xoffset, yoffset);
        },
        [this](const TouchEvent& event) { handleTouch(event); },
        [this](bool visible) {
            if (!visible && m_ui.commandOpen) m_flow.closeCommandInput();
        }
    });
}

void ApplicationInputRouter::beginFrame(RuntimeClock::Tick now,
                                        bool textInputWanted) {
    // Android positions its native editor when text input starts; iOS uses
    // this same rectangle to pan the view above the keyboard.
    m_ui.updateTextInputArea(m_window, m_settings, m_inputs);
    m_inputs.beginFrame(m_window, m_settings, touchConfig(), m_ui.guiScale,
                        textInputWanted);
    if(context()==InputContext::Game)
        dispatchTouchCommands(m_inputs.touchControls.pollGestures(RuntimeClock::seconds(now)));
    updateLongPress();
    const auto before = context();
    auto* bindingMenu = dynamic_cast<SettingsMenu*>(m_ui.activeMenu.get());
    const bool capturing = bindingMenu && bindingMenu->capturingGamepad();
    if (!m_inputs.uiTouch.active) samplePadActions();
    if (!capturing && bindingMenu && bindingMenu == m_ui.activeMenu.get() &&
        bindingMenu->capturingGamepad()) {
        m_inputs.previousGamepadButtons = m_inputs.gamepadButtons;
        return;
    }
    if (context() == before)
        updateGamepadUi(now);
    else
        m_inputs.previousGamepadButtons = m_inputs.gamepadButtons;
}

void ApplicationInputRouter::handleFrameInput(float dt) {
    // ── Handle input ──────────────────────────────────────────
    m_session.setLocalControl(m_flow.state() == GameState::Playing && !m_ui.inventoryOpen &&
        !m_ui.commandOpen && !m_ui.activeMenu && !m_session.isPlayerDead() && !m_window.isMinimized());
    if (m_flow.state() == GameState::Playing && !m_ui.inventoryOpen &&
        !m_ui.commandOpen && !m_ui.activeMenu) {
        double dx, dy;
        m_window.getCursorDelta(dx, dy);
        m_session.handleMouseDelta(static_cast<float>(dx), static_cast<float>(dy),
            m_settings.mouseSensitivity, m_settings.invertMouseY);
        const float padLookX = normalizeGamepadAxis(m_inputs.gamepadAxes[2], m_settings.gamepadDeadzone);
        float padLookY = normalizeGamepadAxis(m_inputs.gamepadAxes[3], m_settings.gamepadDeadzone);
        if (m_settings.invertGamepadY) padLookY = -padLookY;
        m_session.handleMouseDelta(padLookX, padLookY,
            4.0f * m_settings.gamepadLookSensitivity * dt * 60.0f, false);
        const glm::vec2 touchLook = m_inputs.touchControls.consumeLookDelta();
        m_session.handleMouseDelta(touchLook.x, -touchLook.y, .15f, false);
        m_session.handleMovement(m_inputs.state, dt);
    }

    // Track mouse position (always, for inventory/menu hover)
    {
        double pointerDx = 0, pointerDy = 0;
        m_window.getCursorDelta(pointerDx, pointerDy);
        const bool pointerMoved = m_inputs.uiTouch.active || pointerDx != 0.0 || pointerDy != 0.0;
        if (!m_inputs.uiTouch.active && (pointerDx != 0.0 || pointerDy != 0.0))
            m_inputs.uiPointerVisible = true;
        if (!m_inputs.uiTouch.active) m_ui.updateMouseScreenPosition(m_window);
        else {
            m_ui.mouseScreenX = m_inputs.uiTouch.scrolling ? -10000 : m_inputs.uiTouch.position.x;
            m_ui.mouseScreenY = m_inputs.uiTouch.scrolling ? -10000 : m_inputs.uiTouch.position.y;
        }
        if (!m_inputs.uiPointerVisible) m_ui.mouseScreenX = m_ui.mouseScreenY = -10000;

        // Route to inventory hover if open
        if (m_ui.inventoryOpen && pointerMoved && !m_ui.tradeOpen) {
            if (m_ui.creativeCatalogOpen) m_ui.inventory.onMouseMove(
                static_cast<int>(m_ui.mouseScreenX),
                static_cast<int>(m_ui.mouseScreenY));
            if (m_ui.containerOpen) m_ui.containerScreen.onMouseMove(
                static_cast<int>(m_ui.mouseScreenX), static_cast<int>(m_ui.mouseScreenY));
            else if (m_ui.playerInventoryViewOpen(m_session.playerState())) m_ui.survivalInventory.onMouseMove(
                static_cast<int>(m_ui.mouseScreenX), static_cast<int>(m_ui.mouseScreenY));
        }

        // Route to menu hover
        if (m_ui.activeMenu && pointerMoved) {
            m_ui.activeMenu->onMouseMove(m_ui.mouseScreenX, m_ui.mouseScreenY);
        }
    }
}

void ApplicationInputRouter::releaseGameplayActions() {
    handleGameplayAction(false, ButtonAction::Release);
    handleGameplayAction(true, ButtonAction::Release);
    m_inputs.activeButtons.clear();
    m_inputs.waiting.fill(false);
    m_inputs.touchControls.cancelAll();
    m_inputs.touchHudVisible = false;
}

TouchControlConfig ApplicationInputRouter::touchConfig() const {
    return {m_settings.touchSensitivity, m_settings.touchControlSize,
            m_settings.touchControlOpacity, m_settings.touchLeftHanded, &m_settings.widgets};
}

bool ApplicationInputRouter::touchUiVisible() const {
    return m_settings.controlMode == ControlMode::Touch ||
        (m_settings.controlMode == ControlMode::Auto && m_inputs.touchHudVisible);
}

void ApplicationInputRouter::handleKeyEvent(
    int key, int, ButtonAction action, int mods) {
    if (m_inputs.uiTouch.active && (action==ButtonAction::Press || action==ButtonAction::Repeat))
        handleTouch({{},TouchPhase::Cancel,0,0});
    if (action == ButtonAction::Press && m_settings.controlMode == ControlMode::Auto)
        m_inputs.touchHudVisible = false;
    auto* settings = dynamic_cast<SettingsMenu*>(m_ui.activeMenu.get());
    if (settings && (settings->capturingKeyboardMouse() || settings->capturingGamepad())) {
        if (action == ButtonAction::Press) settings->onKeyPress(key, mods);
        return;
    }
    const auto id=lookup(InputDevice::Keyboard,key,mods);
    if(m_ui.stopBenchmark) {
        if(action==ButtonAction::Press && (key==Key::Escape || id==InputAction::Pause))m_ui.stopBenchmark();
        return;
    }
    if(action==ButtonAction::Release && m_inputs.activeButtons.contains(key)) {
        dispatchButton(key,id,action,mods);
        return;
    }
    if(id==InputAction::Fullscreen) { dispatch(id,action); return; }
    if (m_ui.containerOpen && m_ui.containerScreen.wantsTextInput() && (action == ButtonAction::Press || action == ButtonAction::Repeat) && m_ui.containerScreen.onKey(key,mods)) return;
    if (m_ui.commandOpen) {
        if (action == ButtonAction::Press) {
            if (id == InputAction::Complete) {
                m_ui.completeCommand((mods & KeyModifier::Shift) != 0);
            } else {
                m_ui.resetCommandCompletion();
                if (id == InputAction::Cancel) {
                    m_flow.closeCommandInput();
                } else if (id == InputAction::Send) {
                    m_flow.executeCommand();
                } else if (key == Key::Up || key == Key::Down) {
                    m_ui.recallInput(key == Key::Up ? -1 : 1);
                } else if (key == Key::Backspace) {
                    m_ui.commandInput.backspace();
                } else if (key == Key::Delete) {
                    m_ui.commandInput.eraseForward();
                } else if (key == Key::Left) {
                    m_ui.commandInput.moveLeft(
                        (mods & KeyModifier::Shift) != 0);
                } else if (key == Key::Right) {
                    m_ui.commandInput.moveRight(
                        (mods & KeyModifier::Shift) != 0);
                } else if (key == Key::Home) {
                    m_ui.commandInput.moveHome(
                        (mods & KeyModifier::Shift) != 0);
                } else if (key == Key::End) {
                    m_ui.commandInput.moveEnd(
                        (mods & KeyModifier::Shift) != 0);
                } else if ((mods & KeyModifier::Control) != 0 &&
                           key == Key::A) {
                    m_ui.commandInput.selectAll();
                } else if ((mods & KeyModifier::Control) != 0 &&
                           key == Key::C) {
                    m_ui.commandInput.copySelection();
                } else if ((mods & KeyModifier::Control) != 0 &&
                           key == Key::X) {
                    m_ui.commandInput.cutSelection();
                } else if ((mods & KeyModifier::Control) != 0 &&
                           key == Key::V) {
                    m_ui.commandInput.pasteClipboard();
                }
            }
        }
        return;
    }

    // Menus, including the non-pausing sleep overlay, own all keyboard
    // actions while visible.  This keeps Escape as “get up” during sleep
    // instead of opening the pause screen.
    if (action == ButtonAction::Press && m_ui.activeMenu) {
        if (m_ui.activeMenu->wantsTextInput()) {
            m_ui.activeMenu->onKeyPress(key, mods);
            return;
        }
        if (!dispatch(id, action, mods) && ((key != Key::Enter && key != Key::Up && key != Key::Down &&
                                             key != Key::Left && key != Key::Right)))
            m_ui.activeMenu->onKeyPress(key, mods);
        return;
    }

    if (action==ButtonAction::Press && key>=Key::F6 && key<=Key::F9 &&
        m_session.showSimulationStats && m_flow.state()==GameState::Playing &&
        !m_ui.inventoryOpen && !m_ui.activeMenu && !m_session.hostingLan() && !m_session.joiningLan()) {
        m_session.simulationDebugKey(key,mods);
        return;
    }
    if (action==ButtonAction::Press && key==Key::F3 && m_flow.state()==GameState::Playing &&
        !m_ui.inventoryOpen && !m_session.joiningLan()) {
        m_session.showSimulationStats=!m_session.showSimulationStats;
        return;
    }

    if (dispatchButton(key,id,action,mods)) return;
    if (key == Key::Escape && action == ButtonAction::Press && m_flow.state() == GameState::LoadingWorld && m_session.joiningLan()) {
        m_flow.backToMainMenu(); return;
    }
    if (key==Key::Escape && action==ButtonAction::Press && m_ui.inventoryOpen) {
        m_flow.closeInventory();
        return;
    }
    if (m_session.isPlayerDead() && action == ButtonAction::Press &&
        (key == Key::Enter || key == Key::Space)) {
        m_flow.respawnPlayer();
        return;
    }

}

void ApplicationInputRouter::handleTextEvent(std::string_view text) {
    if (m_ui.containerOpen && m_ui.containerScreen.wantsTextInput()) { m_ui.containerScreen.onText(text); return; }
    if (m_ui.commandOpen) m_ui.resetCommandCompletion();
    for (const uint32_t codepoint : decodeUtf8(text)) {
        if (m_ui.commandOpen) {
            std::string encoded; appendUtf8(encoded, codepoint);
            m_ui.commandInput.insert(encoded);
        } else if (m_ui.activeMenu) {
            m_ui.activeMenu->onChar(codepoint);
        }
    }
}

void ApplicationInputRouter::handleMouseButtonEvent(
    int button, ButtonAction action, int mods) {
    if (m_ui.stopBenchmark || m_inputs.uiTouch.active) return;
    m_inputs.uiPointerVisible = true;
    if (action == ButtonAction::Press && m_settings.controlMode == ControlMode::Auto)
        m_inputs.touchHudVisible = false;
    m_ui.updateMouseScreenPosition(m_window);
    if (m_flow.state() == GameState::LoadingWorld && m_session.joiningLan() && button == MouseButton::Left &&
        action == ButtonAction::Release && m_ui.lanCancelContains(m_ui.mouseScreenX, m_ui.mouseScreenY)) {
        m_flow.backToMainMenu(); return;
    }
    if (m_ui.commandOpen && button==MouseButton::Left && action==ButtonAction::Press &&
        m_ui.chatClick(static_cast<float>(m_ui.mouseScreenX),static_cast<float>(m_ui.mouseScreenY))) return;
    auto* settings=dynamic_cast<SettingsMenu*>(m_ui.activeMenu.get());
    if(!(settings && settings->capturingKeyboardMouse()) &&
       dispatchButton(Key::Count+button,lookup(InputDevice::Mouse,button,mods),action,mods)) return;
    if (m_ui.inventoryOpen && (m_ui.tradeOpen ||
        m_ui.playerInventoryViewOpen(m_session.playerState()) || m_ui.containerOpen) &&
        (action == ButtonAction::Press || action == ButtonAction::Release)) {
        if (!m_ui.containerOpen && !m_ui.tradeOpen &&
            m_session.playerState().gameMode() == GameMode::Creative &&
            action == ButtonAction::Press &&
            m_ui.survivalInventory.creativeCatalogButtonContains(
                static_cast<int>(m_ui.mouseScreenX), static_cast<int>(m_ui.mouseScreenY))) {
            m_ui.openCreativeCatalog();
            return;
        }
        if (m_ui.tradeOpen) m_ui.tradeScreen.onMouseButton(
            button, action, static_cast<int>(m_ui.mouseScreenX),
            static_cast<int>(m_ui.mouseScreenY));
        else if (m_ui.containerOpen) m_ui.containerScreen.onMouseButton(
            button, action, static_cast<int>(m_ui.mouseScreenX), static_cast<int>(m_ui.mouseScreenY), mods);
        else m_ui.survivalInventory.onMouseButton(button, action,
            static_cast<int>(m_ui.mouseScreenX), static_cast<int>(m_ui.mouseScreenY), mods);
        return;
    }
    if (action == ButtonAction::Press || action == ButtonAction::Release) {
        if (m_ui.inventoryOpen) {
            if (m_session.playerState().gameMode() == GameMode::Creative &&
                m_ui.creativeCatalogOpen && action == ButtonAction::Press) {
                m_ui.inventory.onMouseClick(button,
                    static_cast<int>(m_ui.mouseScreenX),
                    static_cast<int>(m_ui.mouseScreenY),
                    [this](ItemId id) {
                        m_flow.giveCreativeItem(id);
                    }, [this]() { m_flow.openPlayerInventoryView(); });
            }
        } else if (m_ui.activeMenu) {
            m_ui.activeMenu->onMouseButton(button, action,
                                        m_ui.mouseScreenX, m_ui.mouseScreenY);
        }
    }
}

void ApplicationInputRouter::handleScrollEvent(double, double yoffset) {
    if (m_ui.activeMenu) {
        auto* settings = dynamic_cast<SettingsMenu*>(m_ui.activeMenu.get());
        if (settings && settings->capturingKeyboardMouse())
            m_ui.activeMenu->onScroll(yoffset);
        else if (!dispatch(lookup(InputDevice::Wheel, yoffset > 0 ? 1 : -1, 0), ButtonAction::Press))
            m_ui.activeMenu->onScroll(yoffset);
        return;
    }
    if (m_ui.inventoryOpen && m_session.playerState().gameMode() == GameMode::Creative &&
        m_ui.creativeCatalogOpen && !m_ui.containerOpen && !m_ui.tradeOpen) {
        m_ui.inventory.onScroll(yoffset);
        return;
    }
    if (!yoffset) return;
    int mods = 0;
    for (int key = 224; key <= 231; ++key)
        if (m_inputs.keys[key]) mods |= 1 << ((key % 4 == 0) ? 1 : (key % 4 == 1) ? 0 : key % 4);
    const auto id = lookup(InputDevice::Wheel, yoffset > 0 ? 1 : -1, mods);
    if (m_ui.commandOpen) {
        if (!dispatch(id,ButtonAction::Press,mods)) {
            m_ui.updateMouseScreenPosition(m_window);
            m_ui.chatScrollAt(static_cast<float>(m_ui.mouseScreenX),
                              static_cast<float>(m_ui.mouseScreenY),yoffset>0?1:-1);
        }
        return;
    }
    constexpr int wheelSource=Key::Count+MouseButton::Count+64+int(InputAction::Count);
    dispatchButton(wheelSource,id,ButtonAction::Press,mods);
    if(id==InputAction::Attack||id==InputAction::Use) dispatchButton(wheelSource,id,ButtonAction::Release);
}

InputContext ApplicationInputRouter::context() const {
    if (m_ui.activeMenu) return InputContext::Menu;
    if (m_ui.commandOpen) return InputContext::Chat;
    return m_ui.inventoryOpen ? InputContext::Pack : InputContext::Game;
}

InputAction ApplicationInputRouter::lookup(InputDevice device, int code, int mods) const {
    return resolveAction(m_settings.bindings, context(), [&](const InputBinding& b) {
        return b.device == device && b.code == code && (mods & b.modifier) == b.modifier;
    });
}

bool ApplicationInputRouter::dispatchButton(int source,InputAction id,ButtonAction phase,int mods) {
    auto& held=m_inputs.activeButtons;
    if(phase==ButtonAction::Release) {
        auto it=held.find(source);
        if(it==held.end()) return false;
        id=it->second;
        held.erase(it);
        for(const auto& entry:held) if(entry.second==id) return true;
        return dispatch(id,phase,mods);
    }
    if(id==InputAction::Attack || id==InputAction::Use) {
        if(phase!=ButtonAction::Press) return true;
        const bool active=std::any_of(held.begin(),held.end(),[id](const auto& entry){return entry.second==id;});
        held[source]=id;
        if(active) return true;
    }
    return dispatch(id,phase,mods);
}

bool ApplicationInputRouter::dispatch(InputAction id, ButtonAction action, int mods) {
    if(m_ui.stopBenchmark) {
        if(action==ButtonAction::Press && (id==InputAction::Pause || id==InputAction::Back))m_ui.stopBenchmark();
        return true;
    }
    if (id == InputAction::Count) return false;
    if (id == InputAction::Fullscreen) {
        if (action == ButtonAction::Press) m_window.toggleFullscreen();
        return true;
    }
    if (m_ui.activeMenu) {
        if (id < InputAction::MenuUp || id > InputAction::Back) return false;
        constexpr int keys[] = {Key::Up, Key::Down, Key::Left, Key::Right, Key::Enter, Key::Escape};
        if (action == ButtonAction::Press)
            m_ui.activeMenu->onKeyPress(keys[int(id) - int(InputAction::MenuUp)], mods);
        return true;
    }
    if (m_ui.commandOpen) {
        if (action != ButtonAction::Press) return false;
        if (id == InputAction::Send)
            m_flow.executeCommand();
        else if (id == InputAction::Cancel)
            m_flow.closeCommandInput();
        else if (id == InputAction::Complete)
            m_ui.completeCommand((mods & KeyModifier::Shift) != 0);
        else
            return false;
        return true;
    }
    if (m_flow.state() != GameState::Playing) return false;
    if (action==ButtonAction::Press && !m_ui.inventoryOpen &&
        (id==InputAction::Pause || id==InputAction::Inventory || id==InputAction::Command ||
         id==InputAction::DirectCommand))
        releaseGameplayActions();
    if (action == ButtonAction::Press && !m_ui.inventoryOpen) {
        if (id == InputAction::Pause) {
            m_flow.pause();
            return true;
        }
        if (id == InputAction::PreviousSlot || id == InputAction::NextSlot) {
            m_ui.hotbar.onScroll(id == InputAction::PreviousSlot ? 1.0 : -1.0);
            m_session.queueSlot(m_ui.hotbar.getSelectedSlot());
            return true;
        }
    }
    auto keyBound = [id](InputAction a) { return a == id; };
    if (action == ButtonAction::Press && keyBound(InputAction::Command) &&
        m_flow.state() == GameState::Playing && !m_ui.activeMenu && !m_ui.inventoryOpen &&
        !m_session.isPlayerDead()) {
        m_flow.openCommandInput();
        return true;
    }

    if (action == ButtonAction::Press && keyBound(InputAction::DirectCommand) &&
        m_flow.state() == GameState::Playing && !m_ui.activeMenu && !m_ui.inventoryOpen &&
        !m_session.isPlayerDead()) {
        m_flow.openCommandInput("/");
        return true;
    }

    if (action == ButtonAction::Press && keyBound(InputAction::Inventory)) {
        if (m_flow.state() == GameState::Playing && !m_ui.activeMenu &&
            !m_session.playerState().isSpectator()) {
            if (m_ui.inventoryOpen) {
                m_flow.closeInventory();
            } else {
                m_flow.openInventory();
            }
            return true;
        }
    }

    if (action == ButtonAction::Press && keyBound(InputAction::Perspective) &&
        m_flow.state() == GameState::Playing && !m_ui.activeMenu && !m_ui.inventoryOpen &&
        !m_ui.commandOpen) {
        cyclePerspective();
        return true;
    }

    if (action == ButtonAction::Press && keyBound(InputAction::DropItem) &&
        m_flow.state() == GameState::Playing && !m_ui.activeMenu && !m_ui.inventoryOpen &&
        !m_ui.commandOpen && !m_session.isPlayerDead()) {
        m_flow.dropSelectedItem((mods & KeyModifier::Control) != 0);
        return true;
    }

    if (action == ButtonAction::Press && m_ui.inventoryOpen && !m_ui.tradeOpen &&
        m_flow.state() == GameState::Playing) {
        for (int slot = 0; slot < 9; ++slot) {
            if (!keyBound(static_cast<InputAction>(static_cast<int>(InputAction::Hotbar1) + slot))) continue;
            if (m_ui.containerOpen)
                m_ui.containerScreen.swapHoveredWithHotbar(slot);
            else if (m_ui.playerInventoryViewOpen(m_session.playerState()))
                m_ui.survivalInventory.swapHoveredWithHotbar(slot);
            else if (m_session.playerState().gameMode() == GameMode::Creative) {
                const ItemId item = m_ui.inventory.hoveredItem();
                if (item != ItemId::EMPTY) m_flow.giveCreativeItem(item, slot);
            }
            return true;
        }
        if (keyBound(InputAction::SwapOffhand)) {
            if (m_ui.containerOpen)
                m_ui.containerScreen.swapHoveredWithOffhand();
            else if (m_ui.playerInventoryViewOpen(m_session.playerState()))
                m_ui.survivalInventory.swapHoveredWithOffhand();
            return true;
        }
        if (keyBound(InputAction::DropItem)) {
            ItemStack dropped;
            const bool entire = (mods & KeyModifier::Control) != 0;
            if (m_ui.containerOpen)
                dropped = m_ui.containerScreen.dropHovered(entire);
            else if (m_ui.playerInventoryViewOpen(m_session.playerState()))
                dropped = m_ui.survivalInventory.dropHovered(entire);
            m_flow.dropInventoryItem(dropped);
            return true;
        }
    }

    if (action == ButtonAction::Press && keyBound(InputAction::PickBlock) &&
        m_flow.state() == GameState::Playing && !m_ui.activeMenu && !m_ui.inventoryOpen &&
        !m_session.isPlayerDead()) {
        m_flow.pickBlock();
        return true;
    }

    if (action == ButtonAction::Press && keyBound(InputAction::SwapOffhand) &&
        m_flow.state() == GameState::Playing && !m_ui.activeMenu && !m_ui.inventoryOpen &&
        !m_session.isPlayerDead()) {
        m_flow.swapOffhand();
        return true;
    }

    for (int slot = 0; slot < 9 && action == ButtonAction::Press; ++slot) {
        if (!keyBound(static_cast<InputAction>(static_cast<int>(InputAction::Hotbar1) + slot))) continue;
        if (m_flow.state() == GameState::Playing && !m_ui.activeMenu && !m_ui.inventoryOpen &&
            !m_ui.commandOpen) {
            m_ui.hotbar.selectSlot(slot);
            m_session.queueSlot(m_ui.hotbar.getSelectedSlot());
        }
        return true;
    }

    if ((keyBound(InputAction::Attack) || keyBound(InputAction::Use)) &&
        m_flow.state() == GameState::Playing && !m_ui.inventoryOpen && !m_ui.commandOpen) {
        if (keyBound(InputAction::Attack)) handleGameplayAction(false, action);
        if (keyBound(InputAction::Use) && !m_ui.inventoryOpen) handleGameplayAction(true, action);
        return true;
    }

    return false;
}

void ApplicationInputRouter::samplePadActions() {
    auto& in = m_inputs;
    const auto scene = context();
    if (!m_window.gamepads().available()) in.waiting.fill(false);
    if (scene != in.padContext) {
        in.waiting.fill(false);
        in.padContext = scene;
    }
    auto* menu = dynamic_cast<SettingsMenu*>(m_ui.activeMenu.get());
    if (menu && (menu->capturingGamepad() || menu->capturingKeyboardMouse())) {
        in.waiting.fill(false);
        return;
    }
    auto resolve = [&](GamepadBindingType type, int code) {
        return resolveAction(m_settings.gamepadBindings, scene, [&](const GamepadBinding& b) {
            if (type != b.type || b.code != code) return false;
            if (!b.modifier) return true;
            if (!in.gamepadButtons[b.modifier - 1]) return false;
            in.waiting[b.modifier - 1] = false;
            return true;
        });
    };
    // Arm prefixes before processing the second button, regardless of its index.
    for (int i = 0; i < 32; ++i) {
        if (!in.gamepadButtons[i] || in.previousGamepadButtons[i]) continue;
        for (size_t j = 0; j < INPUT_ACTION_COUNT; ++j) {
            const auto a = InputAction(j);
            if (contextFor(a) == scene)
                eachBinding(effectiveBinding(m_settings.gamepadBindings, a), [&](const auto& b) {
                    if (b.modifier == i + 1) {
                        in.waiting[i] = true;
                        in.deferred[i] = resolve(GamepadBindingType::Button, i);
                    }
                });
        }
    }
    for (int i = 0; i < 32; ++i) {
        if (in.previousGamepadButtons[i] == in.gamepadButtons[i]) continue;
        if (!in.gamepadButtons[i]) {
            if (in.waiting[i]) {
                in.waiting[i] = false;
                dispatch(in.deferred[i], ButtonAction::Press);
            } else if (in.padActions[i] == InputAction::Attack || in.padActions[i] == InputAction::Use)
                dispatchButton(Key::Count+MouseButton::Count+i,in.padActions[i],ButtonAction::Release);
            in.padActions[i] = InputAction::Count;
        } else {
            const auto id = resolve(GamepadBindingType::Button, i);
            in.padActions[i] = id;
            bool prefix = false;
            for (size_t j = 0; j < INPUT_ACTION_COUNT; ++j) {
                const auto a = InputAction(j);
                if (contextFor(a) == scene)
                    eachBinding(effectiveBinding(m_settings.gamepadBindings, a),
                                [&](const auto& b) { prefix |= b.modifier == i + 1; });
            }
            in.padPrefix[i] = prefix;
            if(!prefix && !(scene==InputContext::Menu && id>=InputAction::MenuUp && id<=InputAction::MenuRight))
                dispatchButton(Key::Count+MouseButton::Count+i,id,ButtonAction::Press);
        }
        if(context()!=scene) return;
    }
    for (int i = 0; i < 32; ++i) {
        const float strength = in.gamepadAxes[i / 2] * (i % 2 ? -1.f : 1.f);
        const bool down = strength > (in.axisDown[i] ? .35f : .55f);
        if (in.axisDown[i] == down) continue;
        in.axisDown[i] = down;
        dispatchButton(Key::Count+MouseButton::Count+32+i,resolve(i % 2 ? GamepadBindingType::AxisNegative : GamepadBindingType::AxisPositive, i / 2),
                 down ? ButtonAction::Press : ButtonAction::Release);
        if (context() != scene) return;
    }
}

void ApplicationInputRouter::dispatchTouchCommands(
    const std::vector<TouchCommandEvent>& commands) {
    if (m_ui.activeMenu) return;
    for (const auto& command : commands) {
        InputAction id = InputAction::Count;
        auto phase = ButtonAction::Press;
        switch (command.command) {
        case TouchCommand::Release:
            phase = ButtonAction::Release;
            [[fallthrough]];
        case TouchCommand::Press:
            id = InputAction(command.value);
            break;
        case TouchCommand::AttackRelease:
            phase = ButtonAction::Release;
            [[fallthrough]];
        case TouchCommand::AttackPress:
            id = InputAction::Attack;
            break;
        case TouchCommand::UseRelease:
            phase = ButtonAction::Release;
            [[fallthrough]];
        case TouchCommand::UsePress:
            id = InputAction::Use;
            break;
        case TouchCommand::OpenInventory:
            id = InputAction::Inventory;
            break;
        case TouchCommand::OpenCommand:
            id = InputAction::Command;
            break;
        case TouchCommand::Pause:
            id = InputAction::Pause;
            break;
        case TouchCommand::ChangePerspective:
            id = InputAction::Perspective;
            break;
        case TouchCommand::SelectHotbar:
            id = InputAction(int(InputAction::Hotbar1) + command.value);
            break;
        }
        dispatchButton(Key::Count+MouseButton::Count+64+int(id),id,phase);
        if (m_ui.commandOpen) m_inputs.touchHudVisible=true;
        if (context() != InputContext::Game) break;
    }
}

void ApplicationInputRouter::dispatchUiTouchButton(
    int button, ButtonAction action, const glm::vec2& position) {
    const int x = static_cast<int>(position.x), y = static_cast<int>(position.y);
    if (m_flow.state() == GameState::LoadingWorld && m_session.joiningLan() && button == MouseButton::Left &&
        action == ButtonAction::Release && m_ui.lanCancelContains(x, y)) {
        m_flow.backToMainMenu(); return;
    }
    if (m_ui.inventoryOpen && (m_ui.tradeOpen ||
        m_ui.playerInventoryViewOpen(m_session.playerState()) || m_ui.containerOpen)) {
        if (!m_ui.containerOpen && !m_ui.tradeOpen &&
            m_session.playerState().gameMode() == GameMode::Creative &&
            action == ButtonAction::Press &&
            m_ui.survivalInventory.creativeCatalogButtonContains(x, y)) {
            m_ui.openCreativeCatalog(); return;
        }
        if (m_ui.tradeOpen) m_ui.tradeScreen.onMouseButton(button, action, x, y);
        else if (m_ui.containerOpen) m_ui.containerScreen.onMouseButton(button, action, x, y);
        else m_ui.survivalInventory.onMouseButton(button, action, x, y);
    } else if (m_ui.inventoryOpen) {
        if (action == ButtonAction::Press) m_ui.inventory.onMouseClick(button, x, y,
            [this](ItemId id) { m_flow.giveCreativeItem(id); },
            [this]() { m_flow.openPlayerInventoryView(); });
    } else if (m_ui.activeMenu) m_ui.activeMenu->onMouseButton(button, action, position.x, position.y);
    else if (m_session.isPlayerDead() && action == ButtonAction::Release) m_flow.respawnPlayer();
}

void ApplicationInputRouter::dispatchUiTouchMove(const glm::vec2& position) {
    const int x = static_cast<int>(position.x), y = static_cast<int>(position.y);
    if (m_ui.inventoryOpen && !m_ui.tradeOpen) {
        if (m_ui.creativeCatalogOpen) m_ui.inventory.onMouseMove(x, y);
        if (m_ui.containerOpen) m_ui.containerScreen.onMouseMove(x, y);
        else if (m_ui.playerInventoryViewOpen(m_session.playerState())) m_ui.survivalInventory.onMouseMove(x, y);
    }
    if (m_ui.activeMenu) m_ui.activeMenu->onMouseMove(position.x, position.y);
}

void ApplicationInputRouter::handleUiTouch(const TouchEvent& event,
                                           const glm::vec2& position) {
    if (event.phase == TouchPhase::Begin) {
        if (m_inputs.uiTouch.active) return;
        m_inputs.uiTouch = {event.id, position, position, m_clock.now(), true, false, false, false};
        m_inputs.uiPointerVisible = true;
        dispatchUiTouchMove(position);
        if (m_ui.activeMenu) {
            m_inputs.uiTouch.menuContact = true;
            m_inputs.uiTouch.pointerDrag = m_ui.activeMenu->capturesPointerDrag(position.x, position.y);
            dispatchUiTouchButton(
                MouseButton::Left, ButtonAction::Press, position);
            m_inputs.uiTouch.buttonDown = true;
        }
        return;
    }
    if (!m_inputs.uiTouch.active || event.id != m_inputs.uiTouch.id) return;
    if (event.phase == TouchPhase::Move) {
        m_inputs.uiTouch.position = position;
        const glm::vec2 delta = position - m_inputs.uiTouch.origin;
        const bool scrollSurface = m_ui.activeMenu || (m_ui.inventoryOpen &&
            m_session.playerState().gameMode() == GameMode::Creative &&
            m_ui.creativeCatalogOpen && !m_ui.containerOpen && !m_ui.tradeOpen);
        if (scrollSurface && !m_inputs.uiTouch.pointerDrag &&
            (!m_inputs.uiTouch.buttonDown || m_inputs.uiTouch.menuContact) && std::abs(delta.y) > 24.0f) {
            if (m_inputs.uiTouch.menuContact && m_ui.activeMenu) {
                m_ui.activeMenu->onPointerCancel();
                m_inputs.uiTouch.buttonDown = false;
            }
            const double scroll = delta.y > 0.0f ? -1.0 : 1.0;
            if (m_ui.activeMenu) m_ui.activeMenu->onScroll(scroll); else m_ui.inventory.onScroll(scroll);
            m_inputs.uiTouch.origin = position; m_inputs.uiTouch.scrolling = true;
        } else if (!scrollSurface && !m_inputs.uiTouch.buttonDown && glm::length(delta) > 8.0f) {
            dispatchUiTouchButton(MouseButton::Left, ButtonAction::Press, m_inputs.uiTouch.origin);
            m_inputs.uiTouch.buttonDown = true;
        }
        dispatchUiTouchMove(m_inputs.uiTouch.scrolling ? glm::vec2(-10000) : position); return;
    }
    if (event.phase == TouchPhase::End) {
        if (m_inputs.uiTouch.buttonDown) dispatchUiTouchButton(
            m_inputs.uiTouch.rightButton ? MouseButton::Right : MouseButton::Left,
            ButtonAction::Release, m_inputs.uiTouch.position);
        else if (!m_inputs.uiTouch.scrolling) {
            dispatchUiTouchButton(MouseButton::Left, ButtonAction::Press, m_inputs.uiTouch.position);
            dispatchUiTouchButton(MouseButton::Left, ButtonAction::Release, m_inputs.uiTouch.position);
        }
        m_inputs.uiTouch = {};
        m_inputs.uiPointerVisible = false;
        dispatchUiTouchMove(glm::vec2(-10000));
    }
}

void ApplicationInputRouter::updateLongPress() {
    if (!m_inputs.uiTouch.active || m_inputs.uiTouch.buttonDown || m_inputs.uiTouch.scrolling ||
        !m_ui.inventoryOpen || (!m_ui.tradeOpen &&
        !m_ui.playerInventoryViewOpen(m_session.playerState()) && !m_ui.containerOpen))
        return;
    if (RuntimeClock::seconds(RuntimeClock::elapsed(m_inputs.uiTouch.started, m_clock.now())) < .45)
        return;
    dispatchUiTouchButton(MouseButton::Right, ButtonAction::Press, m_inputs.uiTouch.position);
    m_inputs.uiTouch.buttonDown = true; m_inputs.uiTouch.rightButton = true;
}

void ApplicationInputRouter::handleTouch(const TouchEvent& event) {
    if(m_ui.stopBenchmark) {
        if(event.phase==TouchPhase::Begin)m_ui.stopBenchmark();
        return;
    }
    if (event.phase == TouchPhase::Cancel) {
        releaseGameplayActions();
        m_inputs.touchGameplay.clear();
        m_ui.chatTouch(event,{});
        if (m_ui.activeMenu) m_ui.activeMenu->onPointerCancel();
        m_ui.survivalInventory.onPointerCancel();
        m_ui.containerScreen.onPointerCancel();
        m_inputs.uiTouch = {};
        m_inputs.uiPointerVisible = false;
        dispatchUiTouchMove(glm::vec2(-10000));
        return;
    }
    const WindowSafeArea safe = m_window.safeArea();
    m_inputs.touchControls.configure(
        std::max(1, safe.width / std::max(1, m_ui.guiScale)),
        std::max(1, safe.height / std::max(1, m_ui.guiScale)), touchConfig());
    glm::vec2 position = event.phase == TouchPhase::End && m_inputs.uiTouch.active &&
                         event.id == m_inputs.uiTouch.id
        ? m_inputs.uiTouch.position : m_ui.touchToUi(m_window, event.x, event.y);
    const int uiWidth = std::max(1, safe.width / std::max(1, m_ui.guiScale));
    const int uiHeight = std::max(1, safe.height / std::max(1, m_ui.guiScale));
    if (event.phase == TouchPhase::Begin && m_ui.commandOpen &&
        touchUiVisible() &&
        touchCommandTabRect(uiWidth, uiHeight).contains(position.x, position.y)) {
        m_ui.completeCommand();
        return;
    }
    if (event.phase == TouchPhase::Begin && m_ui.inventoryOpen &&
        touchUiVisible() &&
        touchInventoryCloseRect(uiWidth, uiHeight).contains(position.x, position.y)) {
        m_flow.closeInventory(); return;
    }
    if (m_ui.commandOpen) {
        if (event.phase==TouchPhase::End) m_inputs.touchGameplay.erase(event.id);
        m_ui.chatTouch(event,position);
        return;
    }
    bool gameplay = false;
    if (event.phase == TouchPhase::Begin) {
        gameplay = m_flow.state() == GameState::Playing && !m_ui.inventoryOpen &&
            !m_ui.activeMenu && !m_ui.commandOpen && !m_session.isPlayerDead() &&
            m_settings.controlMode != ControlMode::KeyboardMouse;
        m_inputs.touchGameplay[event.id] = gameplay;
    } else {
        const auto it = m_inputs.touchGameplay.find(event.id);
        gameplay = it != m_inputs.touchGameplay.end() && it->second;
    }
    if (gameplay) {
        m_inputs.touchHudVisible = true;
        TouchEvent converted = event; converted.x = position.x; converted.y = position.y;
        dispatchTouchCommands(m_inputs.touchControls.onTouch(converted));
        // Preserve press/release edges even when a quick tap begins and
        // ends within one event-poll call.
        m_inputs.state.clearVirtual();
        m_inputs.touchControls.applyTo(m_inputs.state);
        m_inputs.state.update(m_settings.bindings);
    } else handleUiTouch(event, position);
    if (event.phase == TouchPhase::End) m_inputs.touchGameplay.erase(event.id);
}

void ApplicationInputRouter::handleGameplayAction(bool use, ButtonAction action) {
    if (m_ui.activeMenu) return;
    if (m_session.joiningLan()) dispatchGameplayAction(use,action);
    else m_session.queueGameplayAction(use,action);
}

void ApplicationInputRouter::dispatchGameplayAction(bool use, ButtonAction action) {
    if (m_ui.inventoryOpen && action==ButtonAction::Press) return;
    if (m_ui.activeMenu) return;
    const int logicalButton = use ? MouseButton::Right : MouseButton::Left;
    const bool pluginUse=use&&action==ButtonAction::Press&&!m_session.playerState().isSpectator();
    if(pluginUse&&!m_session.pluginUse())return;
    if (use && m_session.playerState().activeItem().id == ItemId::FISHING_ROD) {
        m_session.handleMouseButton(logicalButton,action,pluginUse);
        return;
    }
    if (action == ButtonAction::Press && use && !m_session.playerState().isSpectator()) {
        if (const auto villager = m_session.useVillagerRay(3.0f)) {
            if (m_ui.tradeScreen.open(m_session, *villager)) {
                m_session.pluginUse(true);
                m_flow.enterInventory(false);
                m_ui.tradeOpen = true;
                return;
            }
        }
        const auto& player = m_session.playerState();
        const auto hit = m_session.worldState().raycast(player.getEyePosition(), player.getForward(),
            player.isSurvival() ? 3.f : Config::REACH_DISTANCE);
        const bool placing = player.sneakInput() && getItemProps(player.activeItem().id).placedBlock;
        if (hit && !placing) {
            const BlockId target = m_session.worldState().getBlock(
                hit->blockPos.x, hit->blockPos.y, hit->blockPos.z);
            if (target == BlockId::CRAFTING_TABLE) {
                m_flow.openCraftingTable(hit->blockPos);
                m_session.pluginUse(true);
                return;
            }
            if (const auto kind=blockEntityTypeForBlock(target); (kind&&isInventoryContainer(*kind)) || workstationTypeForBlock(target)) {
                if (m_ui.containerScreen.open(m_session, hit->blockPos)) {
                    m_session.pluginUse(true);
                    m_flow.enterInventory(false);
                    m_ui.containerOpen = true;
                    return;
                }
            }
        }
    }
    m_session.handleMouseButton(logicalButton, action,pluginUse);
}

void ApplicationInputRouter::updateGamepadUi(RuntimeClock::Tick now) {
    if (m_inputs.uiTouch.active) {
        m_inputs.previousGamepadButtons = m_inputs.gamepadButtons;
        return;
    }
    auto* settings = dynamic_cast<SettingsMenu*>(m_ui.activeMenu.get());
    if (settings && settings->capturingGamepad()) {
        bool centered = true;
        for (float axis : m_inputs.gamepadAxes) if (std::abs(axis) > .25f) centered = false;
        if (centered) m_inputs.gamepadCaptureArmed = true;
        for (size_t i = 0; i < m_inputs.gamepadButtons.size(); ++i)
            if (m_inputs.gamepadButtons[i] && !m_inputs.previousGamepadButtons[i]) {
                if (i == 4) settings->onKeyPress(Key::Escape);
                else settings->onGamepadBinding({GamepadBindingType::Button, static_cast<int>(i)});
                m_inputs.gamepadCaptureArmed = false; break;
            }
        if (m_inputs.gamepadCaptureArmed && settings->capturingGamepad())
            for (size_t i = 0; i < m_inputs.gamepadAxes.size(); ++i) {
                if (std::abs(m_inputs.gamepadAxes[i]) > .65f) {
                    settings->onGamepadBinding({m_inputs.gamepadAxes[i] > 0
                        ? GamepadBindingType::AxisPositive : GamepadBindingType::AxisNegative,
                        static_cast<int>(i)});
                    m_inputs.gamepadCaptureArmed = false; break;
                }
            }
        m_inputs.previousGamepadButtons = m_inputs.gamepadButtons; return;
    }
    m_inputs.gamepadCaptureArmed = false;
    // A resolved binding owns its button until release, including chord prefixes.
    auto fallback = [&](int button) {
        return m_inputs.gamepadButtons[button] && !m_inputs.padPrefix[button] &&
               m_inputs.padActions[button] == InputAction::Count;
    };
    const bool pressA = fallback(0) && !m_inputs.previousGamepadButtons[0];
    const bool pressB = m_inputs.gamepadButtons[1] && !m_inputs.previousGamepadButtons[1];
    const bool pressX = fallback(2) && !m_inputs.previousGamepadButtons[2];
    const bool pressY = fallback(3) && !m_inputs.previousGamepadButtons[3];
    int navX = (fallback(14) || m_inputs.gamepadAxes[0] > .65f) ? 1 :
               (fallback(13) || m_inputs.gamepadAxes[0] < -.65f) ? -1 : 0;
    int navY = (fallback(12) || m_inputs.gamepadAxes[1] > .65f) ? 1 :
               (fallback(11) || m_inputs.gamepadAxes[1] < -.65f) ? -1 : 0;
    if (m_ui.activeMenu) {
        auto held = [&](InputAction a) {
            for (size_t i = 0; i < m_inputs.padActions.size(); ++i)
                if (m_inputs.gamepadButtons[i] && !m_inputs.padPrefix[i] && m_inputs.padActions[i] == a)
                    return 1;
            return 0;
        };
        navX = held(InputAction::MenuRight) - held(InputAction::MenuLeft);
        navY = held(InputAction::MenuDown) - held(InputAction::MenuUp);
        if (std::abs(m_inputs.gamepadAxes[0]) > .65f) navX = m_inputs.gamepadAxes[0] > 0 ? 1 : -1;
        if (std::abs(m_inputs.gamepadAxes[1]) > .65f) navY = m_inputs.gamepadAxes[1] > 0 ? 1 : -1;
    }
    bool navigate = navX != m_inputs.gamepadNavX || navY != m_inputs.gamepadNavY;
    if ((navX || navY) && now >= m_inputs.gamepadRepeatTick) {
        navigate = true;
        m_inputs.gamepadRepeatTick = now + RuntimeClock::fromSeconds(.12);
    }
    if ((navX != m_inputs.gamepadNavX || navY != m_inputs.gamepadNavY) && (navX || navY))
        m_inputs.gamepadRepeatTick = now + RuntimeClock::fromSeconds(.35);
    m_inputs.gamepadNavX = navX; m_inputs.gamepadNavY = navY;
    navigate = navigate && (navX || navY);
    if (pressB && m_flow.state() == GameState::LoadingWorld && m_session.joiningLan()) { m_flow.backToMainMenu(); return; }
    if (navigate || pressA || pressB || pressX || pressY) m_inputs.uiPointerVisible = false;
    if (m_ui.inventoryOpen) {
        if (navigate) {
            if (m_ui.tradeOpen) m_ui.tradeScreen.onGamepadNavigate(navX, -navY);
            else if (m_ui.containerOpen) m_ui.containerScreen.onGamepadNavigate(navX, -navY);
            else if (m_ui.playerInventoryViewOpen(m_session.playerState())) m_ui.survivalInventory.onGamepadNavigate(navX, -navY);
            else m_ui.inventory.onGamepadNavigate(navX, navY);
        }
        if (m_ui.tradeOpen) {
            if (pressA) m_ui.tradeScreen.onGamepadAction();
        } else if (m_ui.containerOpen) {
            if (pressA) m_ui.containerScreen.onGamepadAction(0);
            if (pressX) m_ui.containerScreen.onGamepadAction(1);
            if (pressY) m_ui.containerScreen.onGamepadAction(2);
        } else if (m_ui.playerInventoryViewOpen(m_session.playerState())) {
            if (pressA) m_ui.survivalInventory.onGamepadAction(0);
            if (pressY) m_ui.survivalInventory.onGamepadAction(2);
            if (pressX && m_ui.survivalInventory.canOpenCatalog()) m_ui.openCreativeCatalog();
            else if (pressX) m_ui.survivalInventory.onGamepadAction(1);
        } else {
            if (pressA) m_ui.inventory.onGamepadAction(true, [this](ItemId id) { m_flow.giveCreativeItem(id); });
            if (pressX) m_flow.openPlayerInventoryView();
        }

    } else if (m_ui.activeMenu && navigate) {
        if (navY)
            dispatch(navY < 0 ? InputAction::MenuUp : InputAction::MenuDown, ButtonAction::Press);
        else if (navX)
            dispatch(navX < 0 ? InputAction::MenuLeft : InputAction::MenuRight, ButtonAction::Press);
    }
    m_inputs.previousGamepadButtons = m_inputs.gamepadButtons;
}

void ApplicationInputRouter::cyclePerspective() {
    m_scene.cyclePerspective();
}
