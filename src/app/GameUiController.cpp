#include "plugins/Runtime.h"
#include "app/GameUiController.h"
#include "ui/ExperienceHud.h"

#include "Config.h"
#include "ui/UIStyle.h"
#include "app/ApplicationInputController.h"
#include "app/GameSession.h"
#if !defined(MINECRAFTC_USE_NAMED_MODULES)
#include "core/Window.h"
#endif
#include "game/ClientSettings.h"
#include "game/SurvivalRules.h"
#include "game/TextWrap.h"
#include "core/Clipboard.h"
#include "player/Player.h"

#include <algorithm>
#include <cmath>

#if defined(MINECRAFTC_USE_NAMED_MODULES)
import minecraftc.core.window;
#endif

namespace {
constexpr float commandLineHeight = 25.0f;
constexpr float commandBottom = 18.0f;
}

std::vector<std::string> GameUiController::commandInputLines(
    int uiWidth, bool touchTabVisible) {
    const float width = std::max(1.0f,
        static_cast<float>(uiWidth - (touchTabVisible ? 122 : 40)));
    return wrapTextPixels("> " + commandInput.text() + "_", width,
        [&](const std::string& text) { return renderer.measureText(text, 1.25f).x; });
}

void GameUiController::updateTextInputArea(
    Window& window, const ClientSettings& settings,
    const ApplicationInputController& inputs) {
    // Calculate with the current surface size before opening the keyboard,
    // including the first frame and frames following a rotation or GUI change.
    guiScale = effectiveGuiScale(window.width(), window.height(), settings.guiScale);
    if (containerOpen && containerScreen.wantsTextInput()) {
        const auto safe = window.safeArea();
        const auto area = projectTextInputArea(safe, window.windowWidth(), window.windowHeight(), window.width(), window.height());
        window.setTextInputArea(&area); return;
    }
    if (!commandOpen) {
        window.setTextInputArea(nullptr);
        return;
    }
    const WindowSafeArea safe = window.safeArea();
    const int uiWidth = std::max(1, safe.width / guiScale);
    const bool touchTabVisible = settings.controlMode == ControlMode::Touch ||
        (settings.controlMode == ControlMode::Auto && inputs.touchHudVisible);
    const auto lines = commandInputLines(uiWidth, touchTabVisible);
    const int capacity=std::max(1,uiTextLineCapacity(safe.height/guiScale,
        commandBottom+12,commandLineHeight));
    float height=11.0f+commandLineHeight*std::min(static_cast<int>(lines.size()),capacity);
    if (touchTabVisible) {
        const TouchRect tab = touchCommandTabRect(uiWidth, safe.height / guiScale);
        height = std::max(height, tab.y + tab.h - commandBottom);
    }
    const WindowSafeArea pixels{
        safe.x + 12 * guiScale,
        safe.y + static_cast<int>(commandBottom) * guiScale,
        std::max(1, (uiWidth - 24) * guiScale),
        static_cast<int>(std::ceil(height * guiScale))};
    const auto area = projectTextInputArea(
        pixels, window.windowWidth(), window.windowHeight(),
        window.width(), window.height());
    window.setTextInputArea(&area);
}

void GameUiController::render(
    const GameSession& session, const ClientSettings& settings,
    ApplicationInputController& inputs, Window& window, GameState state,
    bool showCrosshair) {
    // ── UI Rendering ──────────────────────────────────────────
    const int fbWidth=window.width(),fbHeight=window.height();
    const WindowSafeArea safe = window.safeArea();
    guiScale = effectiveGuiScale(fbWidth, fbHeight, settings.guiScale);
    const int uiWidth = std::max(1, safe.width / guiScale);
    const int uiHeight = std::max(1, safe.height / guiScale);
    renderer.setCanvas(
        static_cast<float>(safe.x) / guiScale,
        static_cast<float>(safe.y) / guiScale,
        static_cast<float>(fbWidth) / guiScale,
        static_cast<float>(fbHeight) / guiScale);

    // Phase 1: Inventory overlay (on top of 3D world)
    if (inventoryOpen) {
        renderer.beginUIFrame(uiWidth, uiHeight);
        renderer.setOpacity(inventoryFade.value);
        renderer.drawRect(0, 0, static_cast<float>(uiWidth), static_cast<float>(uiHeight),
                          glm::vec4(0.f, 0.f, 0.f, .42f));
        renderer.beginMenuGlass({static_cast<float>(mouseScreenX), static_cast<float>(mouseScreenY)});
        if (tradeOpen) {
            tradeScreen.render(renderer, uiWidth, uiHeight,
                static_cast<int>(mouseScreenX), static_cast<int>(mouseScreenY));
        } else if (containerOpen) {
            containerScreen.render(
                renderer, uiWidth, uiHeight, static_cast<int>(mouseScreenX),
                static_cast<int>(mouseScreenY));
        } else if (playerInventoryViewOpen(session.presentedPlayer())) {
            survivalInventory.render(renderer, uiWidth, uiHeight,
                static_cast<int>(mouseScreenX), static_cast<int>(mouseScreenY));
        } else {
            inventory.render(renderer, uiWidth, uiHeight,
                               static_cast<int>(mouseScreenX),
                               static_cast<int>(mouseScreenY));
        }
        renderer.endMenuGlass();
        if ((settings.controlMode == ControlMode::Touch || (settings.controlMode == ControlMode::Auto && inputs.touchHudVisible))) {
            const TouchRect close = touchInventoryCloseRect(uiWidth,uiHeight);
            UiTheme::button(renderer,close.x,close.y,close.w,close.h,
                localization.text("touch.close"),UiTheme::WidgetState::Normal,false,.9f);
        }
        renderer.endUIFrame();
    }

    renderer.setOpacity(1.0f);

    // Phase 2: Hotbar HUD (Playing, no inventory, no menu)
    if (state == GameState::Playing && !inventoryOpen && !activeMenu) {
        renderer.beginUIFrame(uiWidth, uiHeight);
        if (session.showSimulationStats && !session.joiningLan() &&
            !session.metadata().gameRules.boolean(GameRuleId::ReducedDebugInfo)) {
            const auto stats=session.simulationStats();
            const auto& world=session.worldState();
            const auto& counts=world.updateStats();
            const auto decimal=[](double v) {
                const auto s=std::to_string(v);
                return s.substr(0,s.find('.')+3);
            };
            const auto& natural=world.naturalStats();
            const auto& trace=world.simulationTrace();
            const std::array<std::string,7> lines{
                std::string(session.simulationPaused()?"[II] ":"")+
                    (trace.position?"[XYZ] ":trace.region?"[XZ] ":trace.enabled?"[*] ":"")+"TPS "+decimal(stats.tps)+"   MSPT "+decimal(stats.mspt)+
                    "   P95 "+decimal(stats.p95)+"   P99 "+decimal(stats.p99),
                localization.format("simulation.work",{std::to_string(stats.debt),
                    std::to_string(stats.continuations),std::to_string(world.queuedUpdates())}),
                localization.format("simulation.events",{std::to_string(counts.executed),
                    std::to_string(counts.duplicates),std::to_string(counts.canceled)}),
                localization.format("simulation.samples",{std::to_string(world.randomDraws()),
                    std::to_string(world.circuitGraphVisits())}),
                localization.format("simulation.canopy",{std::to_string(natural.leafNodes),
                    std::to_string(natural.leafHits),std::to_string(world.boundaryWaitCount())}),
                localization.format("simulation.topology",{std::to_string(world.topologyBuilds()),
                    std::to_string(world.topologyHits()),std::to_string(counts.deferred)}),
                localization.format("simulation.batch",{std::to_string(natural.batchChanges),
                    std::to_string(natural.batchWrites),std::to_string(natural.batchSkipped)})};
            const float w=std::min(480.f,float(uiWidth)-16);
            renderer.drawRect(8,float(uiHeight)-170.f,w,162,glm::vec4(.025f,.045f,.065f,.88f));
            for(size_t i=0;i<lines.size();++i) {
                const auto scale=UiTheme::fittedScale(renderer,lines[i],1.f,w-16);
                UiTheme::textWithShadow(renderer,lines[i],16,float(uiHeight)-30.f-22.f*float(i),
                    scale,i?glm::vec4(1):glm::vec4(.48f,1,.77f,1));
            }
            const auto pos=session.presentedPlayer().getPosition();
            for(int z=-4;z<=4;++z)for(int x=-4;x<=4;++x) {
                const auto pressure=world.timerPressure(World::worldToChunkX(pos.x)+x,World::worldToChunkZ(pos.z)+z);
                const float t=std::min(1.f,std::log2(1.f+float(pressure))/8);
                renderer.drawRect(8.f+(x+4)*9,float(uiHeight)-180.f-(z+4)*9,8,8,
                    glm::vec4(.1f+.9f*t,.23f+.42f*t,.36f*(1-t),.85f));
            }
        }
        if (!session.presentedPlayer().isSpectator()) {
            hotbar.render(renderer, uiWidth, uiHeight);
            if (session.presentedPlayer().isSurvival()) renderSurvivalHud(session.presentedPlayer(), uiWidth);
            if (showCrosshair)
                renderCrosshairAndMiningProgress(session.presentedPlayer(), uiWidth, uiHeight);
            renderAttackIndicator(session.presentedPlayer(), settings.attackIndicator,
                                  uiWidth, uiHeight);
            if (session.fishingState().phase == FishingPhase::Bite) {
                const std::string hint = localization.text("message.fishing_bite");
                const float scale = UiTheme::fittedScale(renderer,hint,1.1f,uiWidth-24);
                const auto size = renderer.measureText(hint,scale);
                UiTheme::textWithShadow(renderer,hint,(uiWidth-size.x)*.5f,
                    uiHeight*.5f+28,scale,glm::vec4(1,.9f,.5f,1));
            }
            if (itemNameSeconds > 0.0f) renderSelectedItemName(session.presentedPlayer(), uiWidth);
        }
        if ((settings.controlMode == ControlMode::Touch || (settings.controlMode == ControlMode::Auto && inputs.touchHudVisible)))
            inputs.touchControls.render(renderer);
        const auto roster = session.roomRoster();
        if (!roster.empty()) {
            const float width = std::min(210.0f, uiWidth * .42f), x = uiWidth - width - 8;
            const float line = 17, top = uiHeight - 10, height = 26 + line * roster.size();
            renderer.drawRect(x, top - height, width, height, glm::vec4(0,0,0,.48f));
            UiTheme::textWithShadow(renderer, localization.format("lan.players", {std::to_string(roster.size())}), x + 8, top - 20, .9f, glm::vec4(1));
            for (size_t i = 0; i < roster.size(); ++i) {
                const auto& member = roster[i];
                const auto label = member.nickname + " · " + localization.dimensionName(member.dimension);
                const auto scale = UiTheme::fittedScale(renderer, label, .85f, width - 16);
                UiTheme::textWithShadow(renderer, label, x + 8, top - 39 - i * line, scale, glm::vec4(.9f,.95f,1,1));
            }
        }
        auto pluginHud=Plugins::event(MC_HUD);pluginHud.screen_width=static_cast<float>(uiWidth);pluginHud.screen_height=static_cast<float>(uiHeight);Plugins::dispatch(pluginHud);
        renderer.endUIFrame();
    }

    if (commandOpen || chatVisibleSeconds > 0.0f) {
        renderer.beginUIFrame(uiWidth, uiHeight);
        constexpr float lineHeight = commandLineHeight;
        const float textWidth = std::max(1.0f, static_cast<float>(uiWidth - 40));
        auto wrap = [&](const std::string& text, float scale, float width) {
            return wrapTextPixels(text, width,
                [&](const std::string& candidate) {
                    return renderer.measureText(candidate, scale).x;
                });
        };
        std::vector<std::string> inputLines;
        if (commandOpen) {
            const bool touchTabVisible =
                settings.controlMode == ControlMode::Touch ||
                (settings.controlMode == ControlMode::Auto &&
                 inputs.touchHudVisible);
            inputLines = commandInputLines(uiWidth, touchTabVisible);
        }
        const size_t inputCapacity=static_cast<size_t>(std::max(1,
            uiTextLineCapacity(uiHeight,commandBottom+12,lineHeight)));
        if (inputLines.size()>inputCapacity)
            inputLines.erase(inputLines.begin(),inputLines.end()-static_cast<std::ptrdiff_t>(inputCapacity));
        const float inputHeight = commandOpen
            ? 11.0f + lineHeight * static_cast<float>(inputLines.size()) : 0.0f;

        const size_t historyCapacity=static_cast<size_t>(std::min(8,
            uiTextLineCapacity(uiHeight,commandBottom+inputHeight+8,lineHeight)));
        std::vector<std::string> visibleHistory;
        for (auto message = chatHistory.rbegin();
             message != chatHistory.rend() && visibleHistory.size() < historyCapacity;
             ++message) {
            const auto lines = wrap(*message, 1.0f, textWidth);
            for (auto line = lines.rbegin();
                 line != lines.rend() && visibleHistory.size() < historyCapacity; ++line)
                visibleHistory.push_back(*line);
        }
        if (!visibleHistory.empty()) {
            UiTheme::panel(renderer, 12.0f, commandBottom + inputHeight,
                static_cast<float>(uiWidth - 24),
                lineHeight * static_cast<float>(visibleHistory.size()) + 8.0f,
                UiTheme::PANEL, {}, 1.0f, 0.88f);
            for (size_t i = 0; i < visibleHistory.size(); ++i)
                UiTheme::textWithShadow(renderer, visibleHistory[i], 20.0f,
                    23.0f + inputHeight + lineHeight * static_cast<float>(i),
                    1.0f, glm::vec3(1.0f, 0.88f, 0.58f), 0.95f);
        }
        if (commandOpen) {
            UiTheme::panel(renderer, 12.0f, commandBottom,
                static_cast<float>(uiWidth - 24), inputHeight,
                UiTheme::PANEL, {}, 1.0f, 0.92f);
            for (size_t i = 0; i < inputLines.size(); ++i)
                UiTheme::textWithShadow(renderer,
                    inputLines[inputLines.size() - 1 - i],
                    20.0f, 25.0f + lineHeight * static_cast<float>(i),
                    1.25f, glm::vec3(1.0f));
            if (settings.controlMode == ControlMode::Touch ||
                (settings.controlMode == ControlMode::Auto &&
                 inputs.touchHudVisible)) {
                const TouchRect tab = touchCommandTabRect(uiWidth, uiHeight);
                UiTheme::button(renderer, tab.x, tab.y, tab.w, tab.h,
                    localization.text("touch.tab"),
                    UiTheme::WidgetState::Normal, false, 0.0f, 0.92f);
            }
        }
        renderer.endUIFrame();
    }

    // Phase 3: Active menu (overlays everything)
    if (activeMenu) {
        renderer.beginUIFrame(uiWidth, uiHeight);
        renderer.setOpacity(activeMenu->opacity());
        activeMenu->render(renderer, uiWidth, uiHeight);
        renderer.setOpacity(1.0f);
        renderer.endUIFrame();
    }

    lanCancelRect = glm::vec4(0);
    if (state == GameState::LoadingWorld) {
        const auto loading = session.loadingSnapshot();
        const auto& progress = loading.progress;
        const bool preparing = loading.phase != GameSession::LoadingPhase::Chunks;
        const float chunks = progress.total ? static_cast<float>(progress.completed) /
            static_cast<float>(progress.total) : 0.f;
        renderer.beginUIFrame(uiWidth, uiHeight);
        UiTheme::menuBackground(renderer, static_cast<float>(uiWidth),
                                static_cast<float>(uiHeight), true);
        renderer.beginMenuGlass({static_cast<float>(mouseScreenX), static_cast<float>(mouseScreenY)});
        const std::string title = session.joiningLan()&&!session.lanWorldReady()?localization.text("lan.connecting"):
            localization.format("loading.enter_dimension",{localization.dimensionName(session.activeDimension())});
        const float barWidth=std::max(1.0f,std::min(420.0f,uiWidth-80.0f));
        const float panelW = barWidth + 64.0f;
        const float panelX = (uiWidth - panelW) * 0.5f;
        // Reserve the cancel action inside the same lens, even on short canvases.
        const float actionH = session.joiningLan() ? 52.f : 0.f;
        const float height = 76.f + (loading.lodEnabled ? 3.f : 2.f)*50.f + actionH;
        const float fit = std::clamp((uiHeight-16.f)/height, .01f, 1.f);
        const float panelH = height*fit;
        const float panelY = (uiHeight-panelH)*.5f;
        const float contentY = panelY+actionH*fit;
        UiTheme::panel(renderer, panelX, panelY, panelW, panelH,
                       UiTheme::PANEL, {}, 1.0f);
        const float titleScale=UiTheme::fittedScale(renderer,title,2.4f*fit,panelW-40);
        const auto titleSize=renderer.measureText(title,titleScale);
        UiTheme::textWithShadow(renderer, title,
            (uiWidth - titleSize.x) * 0.5f, panelY + panelH - 48.f*fit,titleScale,
            UiTheme::TEXT_TITLE, 1.0f, 2.0f, -2.0f);
        const float barX = panelX + 32.f;
        float barY = contentY + (loading.lodEnabled ? 122.f : 72.f)*fit;
        auto row = [&](const char* key, float value, bool started) {
            const auto label = localization.text(key);
            const auto status = started
                ? std::to_string(static_cast<int>(std::clamp(value,0.f,1.f)*100.f)) + "%"
                : localization.text("loading.waiting");
            const float scale = UiTheme::fittedScale(renderer,status,1.2f*fit,barWidth*.32f);
            const float width = renderer.measureText(status,scale).x;
            const float labelScale = UiTheme::fittedScale(renderer,label,1.2f*fit,barWidth-width-12.f);
            UiTheme::textWithShadow(renderer,label,barX,barY+16.f*fit,labelScale,UiTheme::TEXT);
            UiTheme::textWithShadow(renderer,status,barX+barWidth-width,barY+16.f*fit,scale,
                                    started ? UiTheme::TEXT : UiTheme::TEXT_DIM);
            UiTheme::progressBar(renderer,barX,barY,barWidth,9.f*fit,value,UiTheme::ACCENT);
            barY -= 50.f*fit;
        };
        row(loading.newWorld ? "loading.generating" : "loading.cached",
            preparing ? 1.f : chunks, preparing || progress.total > 0);
        row("loading.preparing", preparing ? chunks : 0.f, preparing);
        if (loading.lodEnabled) row("loading.lod", loading.lodFraction, preparing);
        if (session.joiningLan()) {
            const float cancelWidth = std::min(260.f, barWidth);
            lanCancelRect = {(uiWidth - cancelWidth) * .5f, panelY + 20.f*fit, cancelWidth, 40.f*fit};
            UiTheme::button(renderer, lanCancelRect.x, lanCancelRect.y, lanCancelRect.z, lanCancelRect.w,
                localization.text("lan.cancel_connect"), lanCancelContains(mouseScreenX, mouseScreenY) ? UiTheme::WidgetState::Hover : UiTheme::WidgetState::Normal);
        }
        renderer.endMenuGlass();
        renderer.endUIFrame();
    }

    if (session.isPlayerDead()) {
        renderer.beginUIFrame(uiWidth, uiHeight);
        renderer.drawRect(0, 0, static_cast<float>(uiWidth),
                              static_cast<float>(uiHeight),
                              glm::vec4(0.28f, 0.0f, 0.0f, 0.62f));
        UiTheme::vignette(renderer, static_cast<float>(uiWidth),
                          static_cast<float>(uiHeight),
                          glm::vec4(0.40f, 0.0f, 0.0f, 0.55f));
        const std::string title = localization.text("death.title");
        const float titleScale=UiTheme::fittedScale(renderer,title,3.4f,uiWidth-40.0f);
        auto titleSize=renderer.measureText(title,titleScale);
        UiTheme::textWithShadow(renderer, title,
            (uiWidth - titleSize.x) * 0.5f, uiHeight * 0.58f,titleScale,
            glm::vec3(1.0f, 0.82f, 0.82f), 1.0f, 2.0f, -2.0f);
        const std::string prompt = localization.text("death.respawn");
        const float promptScale=UiTheme::fittedScale(renderer,prompt,1.2f,uiWidth-40.0f);
        auto promptSize=renderer.measureText(prompt,promptScale);
        UiTheme::textWithShadow(renderer, prompt,
            (uiWidth - promptSize.x) * 0.5f, uiHeight * 0.46f,promptScale,
            glm::vec3(1.0f));
        renderer.endUIFrame();
    }
}


GameUiController::GameUiController(
    InventoryModel& inventory, platform::Clipboard& clipboard)
    : survivalInventory(inventory),
      containerScreen(inventory),
      tradeScreen(inventory),
      commandInput({}, 80, &clipboard) { containerScreen.setClipboard(&clipboard); }

void GameUiController::tick(float dt) {
    renderer.advanceTime(dt);
    if (activeMenu) activeMenu->tick(dt);
    if (inventoryOpen) inventoryFade.tick(dt,true,0.16f);
    else inventoryFade.value=0;
    hudTime += std::max(0.0f, dt);
    if (chatVisibleSeconds > 0.0f)
        chatVisibleSeconds = std::max(0.0f, chatVisibleSeconds - dt);
    if (itemNameSeconds > 0.0f)
        itemNameSeconds = std::max(0.0f, itemNameSeconds - dt);
    if (hotbar.getSelectedSlot() != lastHudSlot) {
        lastHudSlot = hotbar.getSelectedSlot();
        itemNameSeconds = 2.0f;
    }
}

void GameUiController::showMessage(const std::string& message) {
    if (message.empty()) return;
    chatHistory.push_back(message);
    while (chatHistory.size() > 100) chatHistory.pop_front();
    chatVisibleSeconds = 8.0f;
}

void GameUiController::openCommand() {
    commandOpen = true;
    commandInput.setText({});
    resetCommandCompletion();
}

void GameUiController::openInventory(bool creativeCatalog) {
    containerOpen = false;
    tradeOpen = false;
    creativeCatalogOpen = creativeCatalog;
    inventoryFade.value=0;
    inventoryOpen = true;
}

void GameUiController::openCreativeCatalog() {
    if (survivalInventory.craftingTable()) return;
    survivalInventory.onClose();
    creativeCatalogOpen = true;
    inventoryFade.value=0;
}

void GameUiController::openPlayerInventoryTab() {
    creativeCatalogOpen = false;
    inventoryFade.value=0;
    survivalInventory.setCraftingTable(false);
}

void GameUiController::closeCommand() {
    commandOpen = false;
    commandInput.setText({});
    resetCommandCompletion();
}

bool GameUiController::completeCommand(bool reverse) {
    if (!commandCompletion.active) {
        commandCompletion.suggestions = commandSuggestions(
            commandInput.text(), commandInput.cursor());
        if (commandCompletion.suggestions.empty()) return false;
        commandCompletion.baseText = commandInput.text();
        commandCompletion.index = reverse
            ? commandCompletion.suggestions.size() - 1 : 0;
        commandCompletion.active = true;
    } else if (reverse) {
        commandCompletion.index = commandCompletion.index == 0
            ? commandCompletion.suggestions.size() - 1
            : commandCompletion.index - 1;
    } else {
        commandCompletion.index =
            (commandCompletion.index + 1) % commandCompletion.suggestions.size();
    }

    const CommandSuggestion& suggestion =
        commandCompletion.suggestions[commandCompletion.index];
    std::string completed = commandCompletion.baseText;
    completed.replace(suggestion.start, suggestion.end - suggestion.start,
                      suggestion.text);
    commandInput.setText(
        std::move(completed), suggestion.start + suggestion.text.size());
    return true;
}

void GameUiController::resetCommandCompletion() {
    commandCompletion = {};
}

bool GameUiController::playerInventoryViewOpen(const Player& player) const {
    if (tradeOpen || containerOpen) return false;
    return player.isSurvival() ||
        (player.gameMode() == GameMode::Creative && !creativeCatalogOpen);
}

void GameUiController::renderSurvivalHud(const Player& player, int screenWidth) {
    const auto& stats = player.survivalStats();
    const UiHotbarLayout bar(screenWidth);
    const float s=bar.scale;
    const float unitW=12*s,gap=2*s;
    renderExperienceHud(renderer,player.experience(),screenWidth);
    const float y=bar.y+bar.height+29*s;
    const float groupW = 10.0f * unitW + 9.0f * gap;
    const float leftX = screenWidth * 0.5f - groupW - 10.0f*s;
    const float rightX = screenWidth * 0.5f + 10.0f*s;
    const float px=1.5f*s;  // pixel size for the icon sprites
    for (int i = 0; i < 10; ++i) {
        const float healthFill = std::clamp(stats.health() - i * 2.0f, 0.0f, 2.0f) * 0.5f;
        const float hungerFill = std::clamp(
            static_cast<float>(stats.hunger()) - i * 2.0f, 0.0f, 2.0f) * 0.5f;
        const float hx = leftX + i * (unitW + gap);
        const float hungerJitter = stats.saturation() <= 0.0f &&
            std::fmod(hudTime * 20.0f + i * 7.0f,
                      std::max(1.0f, stats.hunger() * 3.0f + 1.0f)) < 1.0f
            ? std::sin(hudTime * 91.0f + i * 3.1f) * 1.5f : 0.0f;
        const float fx = rightX + (9 - i) * (unitW + gap);
        auto heart = [&](float x, float fill) {
            if (fill >= 1.0f)
                UiTheme::sprite(renderer, x, y, px, UiTheme::HEART_FULL,
                                UiTheme::HEART_PALETTE);
            else if (fill > 0.0f)
                UiTheme::sprite(renderer, x, y, px, UiTheme::HEART_HALF,
                                UiTheme::HEART_PALETTE);
            else
                UiTheme::sprite(renderer, x, y, px, UiTheme::HEART_EMPTY,
                                UiTheme::HEART_PALETTE);
        };
        auto food = [&](float x, float fill) {
            if (fill >= 1.0f)
                UiTheme::sprite(renderer, x, y + hungerJitter, px, UiTheme::HUNGER_FULL,
                                UiTheme::HUNGER_PALETTE);
            else if (fill > 0.0f)
                UiTheme::sprite(renderer, x, y + hungerJitter, px, UiTheme::HUNGER_HALF,
                                UiTheme::HUNGER_PALETTE);
            else
                UiTheme::sprite(renderer, x, y + hungerJitter, px, UiTheme::HUNGER_EMPTY,
                                UiTheme::HUNGER_PALETTE);
        };
        heart(hx, healthFill);
        food(fx, hungerFill);
    }
    constexpr const char* effectKeys[]={"effect.fireresistance","effect.strength","effect.regeneration","effect.healing","effect.harming","effect.weakness","effect.wither"};
    int effectRow=0;
    for(const auto& effect:player.statusEffects().active()) {
        const uint32_t seconds=(effect.remaining+19)/20;
        const auto label=localization.text(effectKeys[static_cast<size_t>(effect.type)])+" "+std::to_string(effect.amplifier+1)+"  "+std::to_string(seconds/60)+":"+(seconds%60<10?"0":"")+std::to_string(seconds%60);
        UiTheme::textWithShadow(renderer,label,leftX,y+(62+14*effectRow++)*s,.85f*s,UiTheme::TEXT);
    }
    const int armor = totalArmorPoints(player.inventory());
    if (armor > 0) {
        const float armorY=y+16*s;
        for (int i = 0; i < 10; ++i) {
            const float fill = std::clamp((armor - i * 2) * 0.5f, 0.0f, 1.0f);
            const float x = leftX + i * (unitW + gap);
            if (fill>=1)
                UiTheme::sprite(renderer,x,armorY,px,UiTheme::ARMOR_FULL,UiTheme::ARMOR_PALETTE);
            else if (fill>0)
                UiTheme::sprite(renderer,x,armorY,px,UiTheme::ARMOR_HALF,UiTheme::ARMOR_PALETTE);
            else
                UiTheme::sprite(renderer,x,armorY,px,UiTheme::ARMOR_EMPTY,UiTheme::ARMOR_PALETTE);
        }
    }
    if (player.underwater()) {
        const int bubbles = static_cast<int>(std::ceil(player.airFraction() * 10.0f));
        for (int i=0;i<10;++i) {
            const float x = rightX + (9-i)*(unitW+gap);
            if (i < bubbles)
                UiTheme::sprite(renderer, x+s,y+16*s, px,
                                UiTheme::BUBBLE_FULL, UiTheme::BUBBLE_PALETTE);
            else
                UiTheme::sprite(renderer, x+s,y+16*s, px,
                                UiTheme::BUBBLE_EMPTY, UiTheme::BUBBLE_PALETTE);
        }
    }
}

void GameUiController::renderSelectedItemName(const Player& player, int screenWidth) {
    std::string name;
    const auto& stack = player.inventory().slot(
        static_cast<size_t>(hotbar.getSelectedSlot()));
    if (!stack.empty()) name = localization.itemName(stack.id);
    if (name.empty()) return;
    const UiHotbarLayout bar(screenWidth);
    const float scale=UiTheme::fittedScale(renderer,name,1.0f,screenWidth-40.0f);
    const auto size=renderer.measureText(name,scale);
    const float x=(screenWidth-size.x)*.5f,y=bar.y+bar.height+(player.isSurvival()?70:48)*bar.scale;
    const float alpha=std::min(1.0f,itemNameSeconds/.25f);
    UiTheme::rounded(renderer,x-8,y-4,size.x+16,size.y+8,4,
                     UiTheme::withAlpha(UiTheme::PANEL_DEEP,.85f*alpha));
    UiTheme::textWithShadow(renderer,name,x,y,scale,UiTheme::TEXT,alpha);
}

void GameUiController::renderCrosshairAndMiningProgress(const Player& player, int screenWidth, int screenHeight) {
    const float centerX = static_cast<float>(screenWidth) * 0.5f;
    const float centerY = static_cast<float>(screenHeight) * 0.5f;
    constexpr float armLength = 9.0f;
    constexpr float thickness = 2.0f;
    constexpr float centerGap = 2.0f;

    auto drawCrossPart = [&](float x, float y, float width, float height) {
        renderer.drawRect(x - 1.0f, y - 1.0f, width + 2.0f, height + 2.0f,
                          UiTheme::INK);
        renderer.drawRect(x, y, width, height,
                          glm::vec4(1.0f, 1.0f, 1.0f, 0.95f));
    };
    drawCrossPart(centerX - centerGap - armLength, centerY - thickness * 0.5f,
                  armLength, thickness);
    drawCrossPart(centerX + centerGap, centerY - thickness * 0.5f,
                  armLength, thickness);
    drawCrossPart(centerX - thickness * 0.5f, centerY + centerGap,
                  thickness, armLength);
    drawCrossPart(centerX - thickness * 0.5f,
                  centerY - centerGap - armLength, thickness, armLength);

    const float progress = player.getMiningProgress();
    if (progress <= 0.0f) return;
    constexpr float barWidth = 112.0f;
    constexpr float barHeight = 8.0f;
    const float barX = centerX - barWidth * 0.5f;
    const float barY = centerY - 42.0f;
    UiTheme::progressBar(renderer, barX, barY, barWidth, barHeight, progress,
                         UiTheme::ACCENT);
}

void GameUiController::renderAttackIndicator(
    const Player& player, AttackIndicator mode,
    int screenWidth, int screenHeight) {
    if (mode == AttackIndicator::Off) return;
    const float strength = player.attackStrength();
    const bool readyTarget = player.hasChargedAttackTarget();
    if (strength >= 1.0f && !readyTarget) return;
    const glm::vec4 background(0.04f, 0.04f, 0.05f, 0.86f);
    const glm::vec4 fill = readyTarget
        ? glm::vec4(0.95f, 0.95f, 0.95f, 1.0f)
        : glm::vec4(0.78f, 0.80f, 0.84f, 1.0f);
    if (mode == AttackIndicator::Crosshair) {
        constexpr float width = 22.0f;
        constexpr float height = 5.0f;
        const float x = screenWidth * 0.5f - width * 0.5f;
        const float y = screenHeight * 0.5f - 29.0f;
        renderer.drawRect(x - 1.0f, y - 1.0f, width + 2.0f, height + 2.0f,
                          UiTheme::INK);
        renderer.drawRect(x, y, width, height, background);
        renderer.drawRect(x, y, std::floor(width * strength), height, fill);
        if (readyTarget) {
            renderer.drawRect(x + width * 0.5f - 1.0f, y + 8.0f,
                              2.0f, 7.0f, fill);
            renderer.drawRect(x + width * 0.5f - 3.5f, y + 10.5f,
                              7.0f, 2.0f, fill);
        }
        return;
    }

    const UiHotbarLayout bar(screenWidth);
    const float width=6,height=bar.slot;
    if (bar.x<16) {
        UiTheme::progressBar(renderer,bar.x+bar.width-36,bar.y+bar.height+3,
                             28,4,strength,readyTarget?UiTheme::ACCENT:fill);
    } else {
        const float x=bar.x-12,y=bar.y+bar.padY;
        UiTheme::rounded(renderer,x,y,width,height,3,background);
        UiTheme::rounded(renderer,x,y,width,height*strength,3,readyTarget?UiTheme::ACCENT:fill);
    }
}

void GameUiController::updateMouseScreenPosition(Window& window) {
    double windowX = 0.0;
    double windowY = 0.0;
    window.getCursorPos(windowX, windowY);

    int windowWidth = 0;
    int windowHeight = 0;
    int framebufferWidth = 0;
    int framebufferHeight = 0;
    windowWidth = window.windowWidth();
    windowHeight = window.windowHeight();
    framebufferWidth = window.width();
    framebufferHeight = window.height();

    const double scaleX = windowWidth > 0
        ? static_cast<double>(framebufferWidth) / windowWidth : 1.0;
    const double scaleY = windowHeight > 0
        ? static_cast<double>(framebufferHeight) / windowHeight : 1.0;
    const double uiScale = std::max(1, guiScale);
    const WindowSafeArea safe = window.safeArea();
    mouseScreenX = (windowX * scaleX - safe.x) / uiScale;
    mouseScreenY =
        (static_cast<double>(framebufferHeight) - windowY * scaleY - safe.y) / uiScale;
}

glm::vec2 GameUiController::touchToUi(Window& window, double x, double y) const {
    int windowWidth = 0;
    int windowHeight = 0;
    int framebufferWidth = 0;
    int framebufferHeight = 0;
    windowWidth = window.windowWidth();
    windowHeight = window.windowHeight();
    framebufferWidth = window.width();
    framebufferHeight = window.height();
    const double scaleX = windowWidth > 0
        ? static_cast<double>(framebufferWidth) / windowWidth : 1.0;
    const double scaleY = windowHeight > 0
        ? static_cast<double>(framebufferHeight) / windowHeight : 1.0;
    const double uiScale = std::max(1, guiScale);
    const WindowSafeArea safe = window.safeArea();
    return {static_cast<float>((x * scaleX - safe.x) / uiScale),
            static_cast<float>((framebufferHeight - y * scaleY - safe.y) / uiScale)};
}
