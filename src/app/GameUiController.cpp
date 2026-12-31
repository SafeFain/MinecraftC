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
constexpr float choiceHeight = 32.f;
constexpr size_t maxInputLength = 80;

int visibleInputLines(int height,float bottom,size_t lines) {
    // Keep at least one suggestion or the unread prompt accessible on short screens.
    const int capacity=uiTextLineCapacity(static_cast<float>(height),bottom+11+10+42,commandLineHeight);
    return std::clamp(static_cast<int>(lines),1,std::max(1,capacity));
}

std::string parameterHint(const std::string& input,size_t cursor,const Localization& language) {
    if (!input.starts_with('/')) return {};
    const auto prefix=input.substr(0,cursor);
    const auto tokens=command_detail::tokenize(prefix);
    if (tokens.empty()) return {};
    const auto& command=tokens.front().text;
    if (command=="/gamemode")
        return "0 "+language.text("common.survival")+"   1 "+
               language.text("common.creative")+"   3 "+language.text("common.spectator");
    if (command=="/give") return "<item> [1..64]";
    if (command=="/enchant") return "<targets> <enchantment> [level]";
    if (command=="/tp") return "<x> <y> <z>";
    if (command=="/gamerule" && tokens.size()<=2) return "<rule> [<value>]";
    // Only inspect the prefix, so later arguments do not mask the current one.
    const auto parsed=parseCommand(prefix);
    if (!parsed.error || parsed.error->kind!=CommandErrorKind::Expected ||
        parsed.error->expected=="<end>") return {};
    return parsed.error->expected;
}

bool hit(glm::vec4 rect,float x,float y) {
    return rect.z>0 && x>=rect.x && x<rect.x+rect.z && y>=rect.y && y<rect.y+rect.w;
}
}

std::vector<std::string> GameUiController::commandInputLines(
    int uiWidth, bool touchTabVisible) {
    const float width = std::max(1.0f,
        static_cast<float>(uiWidth - (touchTabVisible ? 122 : 40)));
    // Keep whitespace and UTF-8 byte offsets intact for caret and selection.
    std::vector<std::string> lines(1);
    for (auto cp : decodeUtf8(commandInput.text())) {
        std::string glyph;
        appendUtf8(glyph,cp);
        if (!lines.back().empty() && renderer.measureText(lines.back()+glyph,1.25f).x>width)
            lines.emplace_back();
        lines.back()+=glyph;
    }
    return lines;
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
    const float commandBottom = chatInputBottom(uiWidth,safe.height/guiScale);
    const auto lines = commandInputLines(uiWidth, touchTabVisible);
    float height=11.0f+commandLineHeight*visibleInputLines(safe.height/guiScale,commandBottom,lines.size());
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
        if(performanceHud && !session.joiningLan() && !session.hostingLan() &&
           !session.metadata().gameRules.boolean(GameRuleId::ReducedDebugInfo))
            performanceHud(renderer,uiWidth,uiHeight);
        if (session.showSimulationStats && !session.joiningLan() &&
            !session.metadata().gameRules.boolean(GameRuleId::ReducedDebugInfo)) {
            const auto stats=session.simulationStats();
            const auto& world=session.worldDiagnostics();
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
                const auto pressure=world.timerPressure(ChunkCoordinates::worldToChunkX(pos.x)+x,ChunkCoordinates::worldToChunkZ(pos.z)+z);
                const float t=std::min(1.f,std::log2(1.f+float(pressure))/8);
                renderer.drawRect(8.f+(x+4)*9,float(uiHeight)-180.f-(z+4)*9,8,8,
                    glm::vec4(.1f+.9f*t,.23f+.42f*t,.36f*(1-t),.85f));
            }
        }
        const bool compact = commandOpen && !chatFitsHotbar(uiWidth,uiHeight);
        if (!session.presentedPlayer().isSpectator()) {
            if (!compact) hotbar.render(renderer, uiWidth, uiHeight);
            if (session.presentedPlayer().isSurvival() && (!compact || uiHeight>=128))
                renderSurvivalHud(session.presentedPlayer(),uiWidth,compact);
        }
        if (!commandOpen && !session.presentedPlayer().isSpectator()) {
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
        if (!commandOpen && (settings.controlMode == ControlMode::Touch ||
            (settings.controlMode == ControlMode::Auto && inputs.touchHudVisible)))
            inputs.touchControls.render(renderer);
        const auto roster = session.roomRoster();
        if (!commandOpen && !roster.empty()) {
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

    if (state == GameState::Playing && !inventoryOpen && !activeMenu &&
        (commandOpen || chatVisibleSeconds > 0.0f)) {
        const bool touch=settings.controlMode==ControlMode::Touch ||
            (settings.controlMode==ControlMode::Auto && inputs.touchHudVisible);
        const UiHotbarLayout bar(static_cast<float>(uiWidth));
        float bottom=chatInputBottom(uiWidth,uiHeight);
        if (!commandOpen) {
            bottom=bar.y+bar.height+8+bar.scale*(session.presentedPlayer().isSurvival()?105.f:74.f);
            if (touch) bottom=std::max(bottom,uiHeight*.59f);
            if (session.presentedPlayer().isSurvival()) {
                const auto effects=session.presentedPlayer().statusEffects().active().size();
                if (effects) bottom=std::max(bottom,bar.y+bar.height+
                    (98+14*static_cast<float>(effects))*bar.scale+8);
            }
        }
        renderer.beginUIFrame(uiWidth, uiHeight);
        renderChat(uiWidth,uiHeight,touch,bottom);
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
      commandInput({}, maxInputLength, &clipboard) { containerScreen.setClipboard(&clipboard); }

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
    if (reading) ++unreadMessages;
    chatHistory.push_back(message);
    if (chatHistory.size() > 100) {
        chatHistory.pop_front();
        ++firstMessage;
        wrappedCount=0;
    }
    chatVisibleSeconds = 8.0f;
}

void GameUiController::rememberInput() {
    if (commandInput.text().empty()) return;
    sent.push_back(commandInput.text());
    if (sent.size()>100) sent.pop_front();
}

void GameUiController::recallInput(int direction) {
    if (sent.empty()) return;
    if (historyIndex==sent.size()) draft=commandInput;
    if (direction<0 && historyIndex) --historyIndex;
    if (direction>0 && historyIndex<sent.size()) ++historyIndex;
    if (historyIndex==sent.size()) commandInput=draft;
    else commandInput.setText(sent[historyIndex]);
    resetCommandCompletion();
}

void GameUiController::clearChat() {
    closeCommand();
    sent.clear();
    draft.setText({});
    chatHistory.clear();
    rows.clear();
    firstMessage=wrappedCount=historyIndex=0;
    chatVisibleSeconds=0;
}

int GameUiController::bottomRow() const {
    if (!reading) return static_cast<int>(rows.size());
    // Anchor the bottom visible line to a stable message, even across reflow.
    int count=0;
    for (const auto& row:rows) {
        if (row.message>anchorMessage ||
            (row.message==anchorMessage && row.offset>anchorOffset)) break;
        ++count;
    }
    return std::min(static_cast<int>(rows.size()),std::max(count,rowCapacity));
}

void GameUiController::scrollChat(int lines) {
    if (!commandOpen || !rowCapacity || rows.empty()) return;
    const int total=static_cast<int>(rows.size());
    const int end=std::clamp(bottomRow()-lines,std::min(rowCapacity,total),total);
    reading=end<total;
    if (reading) {
        anchorMessage=rows[end-1].message;
        anchorOffset=rows[end-1].offset;
    } else unreadMessages=0;
}

bool GameUiController::chatClick(float x,float y) {
    if (hit(unreadRect,x,y)) {
        reading=false;
        unreadMessages=0;
        return true;
    }
    if (!hit(choicesRect,x,y)) return false;
    const int i=firstChoice+static_cast<int>((y-choicesRect.y)/choiceHeight);
    if (choiceText==commandInput.text() && choiceCursor==commandInput.cursor() &&
        i>=0 && i<static_cast<int>(choices.size())) {
        applyChoice(commandCompletion.active?commandCompletion.baseText:choiceText,choices[i]);
        resetCommandCompletion();
    }
    return true;
}

bool GameUiController::chatScrollAt(float x,float y,int lines) {
    if (hit(choicesRect,x,y)) {
        const int count=static_cast<int>(choicesRect.w/choiceHeight);
        firstChoice=std::clamp(firstChoice+lines,0,std::max(0,static_cast<int>(choices.size())-count));
    } else scrollChat(lines);
    return true;
}

void GameUiController::chatTouch(const TouchEvent& event,glm::vec2 position) {
    if (event.phase==TouchPhase::Cancel) { dragging=false; return; }
    if (event.phase==TouchPhase::Begin && !dragging) {
        chatFinger=event.id;
        dragging=true;
        dragStart=position;
        moved=false;
    }
    if (!dragging || event.id!=chatFinger) return;
    if (event.phase==TouchPhase::End) {
        if (!moved && glm::length(position-dragStart)<10.f) chatClick(dragStart.x,dragStart.y);
        dragging=false;
    } else if (event.phase==TouchPhase::Move) {
        const float dy=dragStart.y-position.y;
        if (glm::length(position-dragStart)>9.f) moved=true;
        if (std::abs(dy)<18.f) return;
        const int steps=static_cast<int>(dy/18.f);
        if (hit(historyRect,dragStart.x,dragStart.y) || hit(choicesRect,dragStart.x,dragStart.y)) {
            chatScrollAt(dragStart.x,dragStart.y,steps);
            dragStart.y-=steps*18.f;
        }
    }
}

void GameUiController::renderChat(int width,int height,bool touch,float bottom) {
    const float w=std::max(1.f,static_cast<float>(width)-24);
    const float top=static_cast<float>(height)-10;
    const glm::vec4 white{.96f,.99f,1,1}, mint{.64f,1,.94f,1};
    auto text=[&](const std::string& value,float x,float y,float scale,glm::vec4 color) {
        UiTheme::textWithShadow(renderer,value,x,y,scale,glm::vec3(color),color.a);
    };
    choicesRect=historyRect=unreadRect={};
    if (commandOpen) {
        const auto lines=commandInputLines(width,touch);
        const int visible=visibleInputLines(height,bottom,lines.size());
        const float h=11+commandLineHeight*visible;
        UiTheme::hudGlass(renderer,12,bottom,w,h);
        const size_t cursor=commandInput.cursor(),anchor=commandInput.anchor();
        size_t start=0;
        int caretLine=0;
        while (caretLine+1<static_cast<int>(lines.size()) &&
               cursor>=start+lines[caretLine].size()) start+=lines[caretLine++].size();
        const int first=std::max(0,caretLine+1-visible);
        start=0;
        for (int i=0;i<first+visible;++i) {
            const auto& line=lines[i];
            const size_t begin=start;
            start+=line.size();
            if (i<first) continue;
            const float y=bottom+7+commandLineHeight*(first+visible-i-1);
            auto xAt=[&](size_t offset) {
                return 20.f+renderer.measureText(line.substr(0,std::clamp(offset,begin,start)-begin),1.25f).x;
            };
            const float a=xAt(std::min(cursor,anchor)),b=xAt(std::max(cursor,anchor));
            if (b>a) renderer.drawRect(a,y-2,b-a,23,{.14f,.63f,.72f,.65f});
            text(line,20,y,1.25f,white);
            if (i==caretLine && std::fmod(hudTime,1.f)<.65f)
                renderer.drawRect(xAt(cursor),y-2,2,23,mint);
        }
        if (touch) {
            const auto tab=touchCommandTabRect(width,height);
            UiTheme::button(renderer,tab.x,tab.y,tab.w,tab.h,localization.text("touch.tab"),
                            UiTheme::WidgetState::Normal,false,0,.92f);
        }
        bottom+=h+5;
        if (choiceText!=commandInput.text() || choiceCursor!=cursor || choicesDirty) {
            choicesDirty=false;
            choiceText=commandInput.text();
            choiceCursor=cursor;
            choices.clear();
            if (commandCompletion.active) choices=commandCompletion.suggestions;
            else if (choiceText.starts_with('/')) choices=commandSuggestions(choiceText,cursor);
            firstChoice=commandCompletion.active ? static_cast<int>(commandCompletion.index) : 0;
        }
        const auto hint=parameterHint(choiceText,choiceCursor,localization);
        const float listTop=top-(reading?36.f:0.f);
        const float hintSpace=!hint.empty() && listTop-bottom>=64 ? 28.f : 0.f;
        const int available=uiTextLineCapacity(listTop,bottom+4+hintSpace,choiceHeight);
        const int count=std::min({available,static_cast<int>(choices.size()),4});
        if (count) {
            firstChoice=std::clamp(firstChoice,0,static_cast<int>(choices.size())-count);
            choicesRect={12,bottom,std::min(w,420.f),count*choiceHeight};
            UiTheme::hudGlass(renderer,12,bottom,choicesRect.z,choicesRect.w);
            for (int i=0;i<count;++i) {
                const auto& value=choices[firstChoice+i].text;
                const float y=bottom+i*choiceHeight;
                const bool selected=commandCompletion.active &&
                    commandCompletion.index==static_cast<size_t>(firstChoice+i);
                if (selected) UiTheme::rounded(renderer,15,y+2,choicesRect.z-6,choiceHeight-4,7,
                                               {.2f,.55f,.56f,.65f});
                text(value,23,y+8,UiTheme::fittedScale(renderer,value,1,choicesRect.z-22),selected?mint:white);
            }
            bottom+=choicesRect.w+4;
        }
        if (!hint.empty() && listTop-bottom>=28) {
            UiTheme::hudGlass(renderer,12,bottom,std::min(w,renderer.measureText(hint,.94f).x+24),24);
            text(hint,22,bottom+4,UiTheme::fittedScale(renderer,hint,.94f,w-20),mint);
            bottom+=28;
        }
    }
    if (reading && unreadMessages && top-bottom>=34) {
        const auto label=localization.format("chat.unread",{std::to_string(unreadMessages)});
        unreadRect={12,bottom,std::min(w,renderer.measureText(label,1).x+32),32};
        UiTheme::hudGlass(renderer,12,bottom,unreadRect.z,32);
        for (int i=0;i<4;++i)
            renderer.drawRect(27.f-i,bottom+12+i*2.f,2.f+i*2.f,2,mint);
        text(label,37,bottom+7,UiTheme::fittedScale(renderer,label,1,w-32),mint);
    }
    // Keep the badge clear of the history viewport.
    if (reading) bottom+=36;
    const float historyWidth=std::min(w,commandOpen?640.f:440.f);
    rowCapacity=std::min(commandOpen?14:4,uiTextLineCapacity(top,bottom+10,commandLineHeight));
    if (!rowCapacity) return;
    if (wrapWidth!=static_cast<int>(historyWidth) || wrappedCount>chatHistory.size()) {
        wrapWidth=static_cast<int>(historyWidth);
        wrappedCount=0;
    }
    if (!wrappedCount) rows.clear();
    for (;wrappedCount<chatHistory.size();++wrappedCount) {
        const auto& message=chatHistory[wrappedCount];
        const auto lines=wrapTextPixels(message,historyWidth-28,[&](const std::string& s) {
            return renderer.measureText(s,1).x;
        });
        size_t pos=0;
        for (const auto& line:lines) {
            const auto offset=message.find(line,pos);
            if (offset!=std::string::npos) pos=offset;
            rows.push_back({firstMessage+wrappedCount,pos,line});
            pos+=line.size();
        }
    }
    const int end=bottomRow(),start=std::max(0,end-rowCapacity);
    if (end==start) return;
    const float fade=commandOpen?1.f:std::min(1.f,chatVisibleSeconds/.7f);
    float panelWidth=historyWidth;
    if (!commandOpen) {
        panelWidth=32;
        for (int i=start;i<end;++i)
            panelWidth=std::max(panelWidth,renderer.measureText(rows[i].text,1).x+24);
    }
    historyRect={12,bottom,panelWidth,(end-start)*commandLineHeight+10};
    UiTheme::hudGlass(renderer,12,bottom,panelWidth,historyRect.w,fade);
    for (int i=start;i<end;++i)
        text(rows[i].text,23,bottom+8+(end-i-1)*commandLineHeight,1,{.96f,.99f,1,fade});
    if (commandOpen)
        UiTheme::scrollBar(renderer,historyWidth+4,bottom+6,3,historyRect.w-12,
                           start,end-start,static_cast<int>(rows.size()));
}

void GameUiController::openCommand() {
    commandOpen = true;
    historyIndex=sent.size();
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
    dragging=reading=false;
    unreadMessages=0;
    historyRect=choicesRect=unreadRect={};
    choices.clear();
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

    choicesDirty=true;
    const CommandSuggestion& suggestion =
        commandCompletion.suggestions[commandCompletion.index];
    applyChoice(commandCompletion.baseText,suggestion);
    return true;
}

void GameUiController::applyChoice(const std::string& base,const CommandSuggestion& suggestion) {
    std::string completed = base;
    completed.replace(suggestion.start, suggestion.end - suggestion.start,
                      suggestion.text);
    if (utf8CodepointCount(completed)<=maxInputLength)
        commandInput.setText(std::move(completed), suggestion.start + suggestion.text.size());
}

void GameUiController::resetCommandCompletion() {
    choicesDirty=true;
    commandCompletion = {};
    firstChoice=0;
}

bool GameUiController::playerInventoryViewOpen(const Player& player) const {
    if (tradeOpen || containerOpen) return false;
    return player.isSurvival() ||
        (player.gameMode() == GameMode::Creative && !creativeCatalogOpen);
}

void GameUiController::renderSurvivalHud(const Player& player, int screenWidth, bool compact) {
    const auto& stats = player.survivalStats();
    const UiSurvivalLayout bar(static_cast<float>(screenWidth));
    const float s = bar.scale;
    const float px = bar.pixel;
    const float y = compact ? 6.f : bar.iconsY;
    if (!compact) renderExperienceHud(renderer, player.experience(), bar);
    for (int i = 0; i < 10; ++i) {
        const float health = stats.health() - i * 2.0f;
        const int hunger = stats.hunger() - i * 2;
        const float jitter = stats.saturation() <= 0.0f &&
            std::fmod(hudTime * 20.0f + i * 7.0f, stats.hunger() * 3.0f + 1.0f) < 1.0f
            ? std::sin(hudTime * 91.0f + i * 3.1f) * px : 0.0f;
        UiTheme::sprite(renderer, bar.heartX(i), y, px,
            health >= 2 ? UiTheme::HEART_FULL : health > 0 ? UiTheme::HEART_HALF : UiTheme::HEART_EMPTY,
            UiTheme::HEART_PALETTE);
        UiTheme::sprite(renderer, bar.foodX(i), y + jitter, px,
            hunger >= 2 ? UiTheme::HUNGER_FULL : hunger > 0 ? UiTheme::HUNGER_HALF : UiTheme::HUNGER_EMPTY,
            UiTheme::HUNGER_PALETTE);
    }
    if (compact) return;
    constexpr const char* effectKeys[]={"effect.fireresistance","effect.strength","effect.regeneration","effect.healing","effect.harming","effect.weakness","effect.wither"};
    int effectRow=0;
    if (!commandOpen) for(const auto& effect:player.statusEffects().active()) {
        const uint32_t seconds=(effect.remaining+19)/20;
        const auto label=localization.text(effectKeys[static_cast<size_t>(effect.type)])+" "+std::to_string(effect.amplifier+1)+"  "+std::to_string(seconds/60)+":"+(seconds%60<10?"0":"")+std::to_string(seconds%60);
        UiTheme::textWithShadow(renderer,label,bar.x,y+(76+14*effectRow++)*s,.85f*s,UiTheme::TEXT);
    }
    const int armor = totalArmorPoints(player.inventory());
    if (armor > 0) {
        const float armorY=y+10*px;
        for (int i = 0; i < 10; ++i) {
            const float fill = std::clamp((armor - i * 2) * 0.5f, 0.0f, 1.0f);
            const float x = bar.heartX(i);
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
            const float x = bar.foodX(i) + .5f*px;
            if (i < bubbles)
                UiTheme::sprite(renderer, x,y+10*px, px,
                                UiTheme::BUBBLE_FULL, UiTheme::BUBBLE_PALETTE);
            else
                UiTheme::sprite(renderer, x,y+10*px, px,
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
    const float width = 6 * bar.scale;
    const float x = std::max(1.f, bar.x - width - 6 * bar.scale);
    const float y = bar.y + bar.padY;
    UiTheme::rounded(renderer,x,y,width,bar.slot,width*.5f,background);
    UiTheme::rounded(renderer,x,y,width,bar.slot*strength,width*.5f,readyTarget?UiTheme::ACCENT:fill);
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
