#include "plugins/Runtime.h"
#include "world/WorldPresentation.h"
#include "model/GltfLoader.h"
#include "plugins/PluginManager.h"
#include "ui/PluginMenu.h"
#include "ui/SkinMenu.h"
#include "app/Application.h"
#include "renderer/StartupAnimation.h"
#include "app/ApplicationInputController.h"
#include "app/ApplicationInputRouter.h"
#include "app/GameFlowController.h"
#include "app/GameScenePresenter.h"
#include "app/GameSession.h"
#include "app/GameUiController.h"
#include "core/Window.h"
#include "core/LanDiscovery.h"
#include "core/ApplicationHost.h"
#include "core/Input.h"
#include "core/Platform.h"
#include "core/RuntimeClock.h"
#include "core/TextEditBuffer.h"
#include "platform/sdl/SdlClipboard.h"
#include "platform/sdl/SdlPlatformPaths.h"
#include "core/AssetStore.h"
#include "renderer/Camera.h"
#include "renderer/Frustum.h"
#include "renderer/RenderEnvironment.h"
#include "renderer/ParticleSystem.h"
#include "renderer/CameraEffects.h"
#include "renderer/HeldItemRenderer.h"
#include "Config.h"
#include "player/Player.h"
#include "player/PlayerVisual.h"
#include "player/PlayerRenderer.h"
#include "threading/ThreadPool.h"
#include "ui/UIRenderer.h"
#include "ui/Menu.h"
#include "ui/SettingsMenu.h"
#include "ui/LanMenu.h"
#include "ui/Hotbar.h"
#include "ui/Inventory.h"
#include "ui/SurvivalInventory.h"
#include "ui/ContainerScreen.h"
#include "ui/TouchControls.h"
#include "debug/Log.h"
#include "debug/CrashHandler.h"
#include "debug/PerformanceReport.h"
#include "game/SaveStore.h"
#include "game/WorldCatalog.h"
#include "game/Command.h"
#include "game/Weather.h"
#include "game/SurvivalRules.h"
#include "game/ClientSettings.h"
#include "game/Localization.h"
#include "game/SurvivalSession.h"
#include "game/InventoryInteraction.h"
#include "core/Utf8.h"
#include "game/TextWrap.h"
#include "world/WorldGenContext.h"
#include "entity/EntityManager.h"
#include "entity/ProjectileLogic.h"
#include "audio/AudioSystem.h"
#include "renderer/ChunkRenderScene.h"
#include "renderer/TexturedCubeScene.h"
#include "renderer/backend/vulkan/VulkanRenderer.h"
#include "renderer/backend/vulkan/VulkanUIRenderer.h"
#include <stdexcept>
#include <exception>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <filesystem>
#include <vector>
#include <deque>
#include <random>
#include <iostream>
#include <limits>
#include <optional>
#include <iomanip>
#include <unordered_map>

namespace {
class PerformanceMenu final : public Menu {
    std::vector<Button> buttons;
    int focus = 0, pressed = -1;

  public:
    std::function<std::string()> status;
    void add(const std::string &text, std::function<void()> run) {
        buttons.emplace_back(text, std::move(run));
    }
    void render(UIRenderer &ui, int width, int height) override {
        auto glass = drawBackdrop(ui, float(width), float(height), MenuBackdrop::Blocks);
        const float w = std::min(360.f, width - 24.f);
        const float h = std::min(48.f, (height - 64.f) / float(buttons.size()));
        const float x = (width - w) * .5f, bottom = (height - h * buttons.size() - 42.f) * .5f;
        const auto title = status();
        ui.renderText(title, x, bottom + h * buttons.size() + 12.f,
                      std::min(1.1f, w / std::max(1.f, ui.measureText(title, 1.f).x)), glm::vec3(1));
        for (int i = 0; i < int(buttons.size()); ++i) {
            auto &b = buttons[i];
            b.setPosition(x, bottom + h * (buttons.size() - 1 - i));
            b.setSize(w, h - 4);
            b.setSelected(i == focus);
            b.setPressed(i == pressed);
            prepareButton(b);
            b.render(ui);
        }
    }
    void activate(int index) {
        auto copy = buttons[index];
        copy.activate();
    }
    void onKeyPress(int key, int) override {
        const int n = int(buttons.size());
        if (key == Key::Escape)
            activate(n - 1);
        else if (key == Key::Up)
            focus = (focus + n - 1) % n;
        else if (key == Key::Down)
            focus = (focus + 1) % n;
        else if (key == Key::Enter)
            activate(focus);
    }
    void onMouseMove(double x, double y) override {
        for (int i = 0; i < int(buttons.size()); ++i)
            if (buttons[i].containsPoint(float(x), float(y)))
                focus = i;
    }
    void onPointerCancel() override { pressed = -1; }
    void onMouseButton(int button, ButtonAction action, double x, double y) override {
        if (button != MouseButton::Left)
            return;
        onMouseMove(x, y);
        const bool inside = buttons[focus].containsPoint(float(x), float(y));
        if (action == ButtonAction::Press)
            pressed = inside ? focus : -1;
        else if (action == ButtonAction::Release && std::exchange(pressed, -1) == focus && inside)
            activate(focus);
    }
};
} // namespace

class Application final : public ApplicationHost {
public:
    explicit Application(RuntimePaths paths, bool safeMode)
        : m_paths(std::move(paths)),
          m_assets(m_paths.assetRoot),
          m_plugins(m_paths,m_modelAssets),m_safeMode(safeMode),
          m_window(Config::WINDOW_WIDTH, Config::WINDOW_HEIGHT, "MinecraftC"),
          m_renderer(std::make_unique<VulkanRenderer>()),
          m_session(m_paths.savesDirectory(), [this] {
              GameSessionServices sessionServices;
              sessionServices.flushPluginOperations=[this] { m_plugins.flushOperations(); };
              return sessionServices;
          }()),
          m_ui(m_session.inventory(), m_clipboard),
          m_flow(m_session, m_ui, m_scene, m_audio, m_window, m_runtimeClock,
                 m_clientSettings, m_clipboard),
          m_router(m_window, m_ui, m_session, m_inputs, m_scene,
                   m_clientSettings, m_flow, m_runtimeClock)
    {}

    ~Application() override { shutdown(); }
    void start() { initialize(); }
    bool iterate() override {
        if (!m_running || m_window.shouldClose()) return false;
        if (m_backgrounded) { RuntimeClock::sleepMilliseconds(100); return true; }
        if (m_startup != Startup::Playing) return advanceStartup();
        if (m_graphicsResetPending) restoreGraphics();
        return runFrame();
    }
    void event(ApplicationEvent event, const void* nativeEvent) override {
        if (nativeEvent) m_window.handleEvent(nativeEvent);
        switch (event) {
            case ApplicationEvent::EnterBackground:
                if(runningScene>=0)interrupted=finishRequested=true;
                m_animation.pause();
                m_renderer->suspendPresentation();
                m_backgrounded = true;
                if (m_startup != Startup::Playing) break;
                m_lanDiscovery.stopBrowsing(); m_lanDiscovery.stopAdvertising();
                m_router.releaseGameplayActions();
                m_inputs.clearPhysical(m_clientSettings);
                m_flow.saveCurrentWorld();
                if (m_session.joiningLan()) m_flow.backToMainMenu();
                else m_session.closeLanRoom();
                break;
            case ApplicationEvent::EnterForeground:
                m_renderer->resumePresentation();
                m_backgrounded = false;
                m_lastFrameTick = m_runtimeClock.now();
                break;
            case ApplicationEvent::GraphicsReset:
                if(runningScene>=0)interrupted=finishRequested=true;
                m_graphicsResetPending = true;
                break;
            case ApplicationEvent::LowMemory:
                LOG_WARN("The platform reported low memory");
                break;
            case ApplicationEvent::Terminating:
                if (m_startup == Startup::Playing) m_flow.saveCurrentWorld();
                m_savedForTermination = true;
                m_running = false;
                break;
            case ApplicationEvent::Input:
                break;
        }
    }
    void shutdown() override { if(!m_cleaned){m_cleaned=true;cleanup();} }

private:
    RuntimePaths m_paths;
    AssetStore m_assets;
    std::shared_ptr<model::ModelAssetCache> m_modelAssets=std::make_shared<model::ModelAssetCache>();
    Plugins::PluginManager m_plugins;
    bool m_safeMode=false;
    platform::sdl::SdlClipboard m_clipboard;
    Window      m_window;
    std::unique_ptr<VulkanRenderer> m_renderer;
    GameSession m_session;
    std::unique_ptr<Skins::Library> m_skins;
    Platform::LanDiscovery m_lanDiscovery;
    GameScenePresenter m_scene;
    GameUiController m_ui;
    ApplicationInputController m_inputs;
    bool        m_running = true;
    bool        m_cleaned = false;
    bool        m_backgrounded = false;
    bool        m_graphicsResetPending = false;
    bool        m_savedForTermination = false;

    // ── UI / State ────────────────────────────────────────────────────
    RuntimeClock m_runtimeClock;
    RuntimeClock::Tick m_lastFrameTick = 0;
    AudioSystem m_audio;
    ClientSettings m_clientSettings;
    GameSession::Feedback m_sessionFeedback;
    GameFlowController m_flow;
    ApplicationInputRouter m_router;

    void initialize() {
        // ── Debug infrastructure ────────────────────────────────────────
        std::error_code directoryError;
        std::filesystem::create_directories(m_paths.dataRoot, directoryError);
        if (directoryError)
            throw std::runtime_error("Cannot create user data directory: " +
                                     directoryError.message());
        Debug::Log::init(Debug::LogLevel::Trace, Config::LogConfig::FILE_OUTPUT,
                         m_paths.logFile());
        Debug::installCrashHandlers();

        m_renderer->startPresentation(m_window, m_paths.assetRoot);
        m_window.setResizeCallback([this](int width, int height) {
            m_renderer->resize(width, height);
        });
    }

    enum class Startup { FirstFrame, Plugins, Atlas, Models, Scene, Audio, Ui, Menu, Ready, Playing };
    Startup m_startup = Startup::FirstFrame;
    startup::Timeline m_animation;

    bool advanceStartup() {
        if (m_window.isMinimized()) {
            m_animation.pause();
            RuntimeClock::sleepMilliseconds(50);
            m_window.finishEventFrame();
            return true;
        }
        const auto started = m_runtimeClock.now();
        if (m_startup == Startup::Ready && m_animation.finished) {
            if (m_graphicsResetPending) restoreGraphics();
            m_lastFrameTick = started;
            const bool running = runFrame();
            if (m_renderer->firstFramePresented()) {
                m_router.bind();
                m_startup = Startup::Playing;
            }
            return running;
        }
        const double now = RuntimeClock::seconds(started);
        const double time = m_animation.sample(now);
        if (m_renderer->presentStartup(time)) {
            m_animation.presented(now, time);
            switch (m_startup) {
                case Startup::FirstFrame:
                    m_startup = Startup::Plugins;
                    break;
                case Startup::Plugins:
                    initializePlugins();
                    if (m_window.shouldClose() || !m_running) return false;
                    m_renderer->prepareStartupAtlas();
                    m_startup = Startup::Atlas;
                    break;
                case Startup::Atlas:
                    if (m_renderer->finishStartupAtlas()) m_startup = Startup::Models;
                    break;
                case Startup::Models:
                    m_session.initializeEntityModels(m_paths.assetRoot, *m_renderer);
                    m_startup = Startup::Scene;
                    break;
                case Startup::Scene:
                    m_scene.initialize(*m_renderer, m_paths.assetRoot);
                    m_startup = Startup::Audio;
                    break;
                case Startup::Audio:
                    m_audio.initialize(&m_assets);
                    m_startup = Startup::Ui;
                    break;
                case Startup::Ui:
                    initializeUiGraphics();
                    m_startup = Startup::Menu;
                    break;
                case Startup::Menu:
                    initializeMenu();
                    m_startup = Startup::Ready;
                    break;
                case Startup::Ready:
                case Startup::Playing:
                    break;
            }
        } else {
            m_animation.pause();
        }
        m_window.finishEventFrame();
        m_runtimeClock.sleepUntil(started + RuntimeClock::fromSeconds(1.0 / 60.0));
        return true;
    }

    void initializePlugins() {
        // Package registration is main-thread only. Yield at definition boundaries
        // without allowing a rendering error to be mistaken for a rejected plugin.
        std::exception_ptr failure;
        auto next = m_runtimeClock.now() + RuntimeClock::fromSeconds(1.0 / 60);
        m_plugins.initialize(m_safeMode, [&] {
            const auto tick = m_runtimeClock.now();
            if (failure || tick < next) return;
            next = tick + RuntimeClock::fromSeconds(1.0 / 60);
            try {
                pumpStartupEvents(*this);
                if (!m_running || m_window.shouldClose() || m_window.isMinimized() || m_backgrounded) {
                    m_animation.pause();
                    return;
                }
                const double now = RuntimeClock::seconds(tick);
                const double time = m_animation.sample(now);
                if (m_renderer->presentStartup(time)) m_animation.presented(now, time);
                else m_animation.pause();
            } catch (...) {
                failure = std::current_exception();
            }
        });
        if (failure) std::rethrow_exception(failure);
        m_ui.inventory=CreativeInventory{};
        Plugins::contextProvider()=[this]{return m_session.pluginContext();};
        m_plugins.renderDraw=[this](size_t owner,const MC_RenderDraw& draw){return m_renderer->pluginDraw(owner,draw);};
        m_plugins.renderScene=[this](size_t owner,uint64_t index,MC_RenderHandle pipeline){return m_renderer->pluginSceneDraw(owner,index,pipeline);};
        m_plugins.renderBuffer=[this](size_t owner,MC_RenderHandle handle,const void* data,uint32_t bytes){return m_renderer->pluginUpdateBuffer(owner,handle,data,bytes);};
        m_plugins.spawnEntity=[this](uint32_t d,uint16_t t,const double* p){return m_session.pluginSpawnEntity(d,t,p);};
        m_plugins.entitySnapshot=[this](uint32_t d,uint64_t id,MC_EntitySnapshot& out,std::string& state){return m_session.pluginEntitySnapshot(d,id,out,state);};
        m_plugins.removeEntity=[this](uint32_t d,uint64_t id){return m_session.pluginRemoveEntity(d,id);};
        m_plugins.entityIntent=[this](uint32_t d,uint64_t id,const MC_EntityIntent& intent){return m_session.pluginEntityIntent(d,id,intent);};
        m_plugins.blockInteraction=[this](uint32_t dim,int32_t x,int32_t y,int32_t z,bool button,bool open){return m_session.pluginBlockInteraction(dim,x,y,z,button,open);};
        m_plugins.travelPlayer=[this](uint64_t id,uint32_t dim){const bool result=m_session.pluginTravel(id,dim);if(result&&!id)m_flow.beginDimensionLoading();return result;};
        m_plugins.locateStructure=[this](uint32_t dim,const std::string& key,int32_t x,int32_t z,uint32_t range,MC_LocatedStructure& out){return m_session.pluginLocateStructure(dim,key,x,z,range,out);};
        m_plugins.actionTarget=[this](uint64_t id,const std::string& key,bool preview,MC_ActionTarget& out){return m_session.pluginActionTarget(id,key,preview,out);};
        m_plugins.actionState=[this](uint64_t id){return m_session.pluginActionState(id);};
        m_plugins.executeAction=[this](uint64_t id,const std::string& key){const auto before=m_session.activeDimension();const bool done=m_session.pluginExecuteAction(id,key);if(done&&!id&&before!=m_session.activeDimension())m_flow.beginDimensionLoading();return done;};
        Plugins::useDispatcher()=[this](uint64_t id,const std::string& key){return m_session.pluginUseAction(id,key);};
        Plugins::actionDispatcher()=m_plugins.executeAction;Plugins::targetDispatcher()=m_plugins.actionTarget;
        m_plugins.actionCooldown=[this](uint64_t id,const std::string& key,float& out){return m_session.pluginActionCooldown(id,key,out);};
        m_plugins.teleportPlayer=[this](uint64_t id,uint32_t dim,const double* p){return m_session.pluginTeleport(id,dim,p);};
        m_plugins.dimensionTime=[this](uint32_t dim,MC_DimensionTime& out){return m_session.pluginDimensionTime(dim,out);};
        m_plugins.setDimensionTime=[this](const MC_DimensionTime& t){return m_session.pluginSetDimensionTime(t);};
        m_plugins.emitParticle=[this](const MC_ParticleEmission& e){return m_session.pluginEmitParticle(e);};
        m_plugins.emitParticleV2=[this](const MC_ParticleInstanceV2& e){return m_session.pluginEmitParticleV2(e);};
        m_plugins.operations.players=[this]{return m_session.pluginPlayers();};
        m_plugins.operations.playerById=[this](uint64_t id,MC_PlayerSnapshot& out,uint32_t& dimension){return m_session.pluginPlayerById(id,out,dimension);};
        m_plugins.operations.player=[this](MC_PlayerSnapshot& p){return m_session.pluginPlayer(p);};
        m_plugins.operations.getBlock=[this](int32_t x,int32_t y,int32_t z,uint16_t& id){return m_session.pluginGetBlock(x,y,z,id);};
        m_plugins.operations.setBlock=[this](int32_t x,int32_t y,int32_t z,uint16_t id){return m_session.pluginSetBlock(x,y,z,id);};
        m_plugins.operations.giveItem=[this](uint16_t id,uint32_t count){return m_session.pluginGiveItem(id,count);};
        m_plugins.operations.worldDirectory=[this]{return m_session.pluginWorldDirectory();};
        m_plugins.operations.hudRect=[this](float x,float y,float w,float h,const glm::vec4& c){m_ui.renderer.drawRect(x,y,w,h,c);};
        m_plugins.operations.hudText=[this](float x,float y,const std::string& text,const glm::vec4& c){m_ui.renderer.renderTextAlpha(text,x,y,1,glm::vec3(c),c.a);};
        m_plugins.operations.hudImage=[this](float x,float y,float w,float h,uint16_t tile,const glm::vec4& c){m_ui.renderer.drawAtlasIcon(x,y,w,h,tile,c);};
        m_clientSettings = ClientSettings::load(m_paths.settingsFile());
        if(m_clientSettings.backupPending) {
            m_clientSettings.resetBindings();
            m_clientSettings.resetGamepadBindings();
            m_clientSettings.touchLeftHanded=false;
            m_clientSettings.touchControlSize=1;
            m_clientSettings.touchControlOpacity=.65f;
            if(m_clientSettings.save(m_paths.settingsFile())) m_clientSettings.backupPending=false;
            else LOG_WARN("Controls upgrade could not save backup or defaults");
        }
        m_ui.localization.load(m_paths.assetRoot);
        m_ui.localization.setLanguage(m_clientSettings.language);
        m_ui.renderer.setLocalization(m_ui.localization);
        applyClientSettings(false);

        m_renderer->setModelAssets(m_modelAssets);
    }

    void initializeMenu() {
        // Start with cursor visible (main menu)
        m_window.setCursorLocked(false);

        // Set up thread pool for async mesh building
        m_session.setBlockBreakCallback(
            [this](const glm::ivec3& position, BlockId block) {
                m_session.emitBlockBreak(position, block);
                m_window.gamepads().rumble(.18f, 70, m_clientSettings.gamepadRumble);
            });
        m_session.setDamageCallback(
            [this](float amount) {
                if (m_session.isSleeping())
                    m_session.cancelSleep(m_sessionFeedback);
                m_scene.onPlayerDamaged(amount);
                m_window.gamepads().rumble(std::min(1.0f, .2f + amount * .08f),
                                           140, m_clientSettings.gamepadRumble);
            });
        m_session.setCombatCallback(
            [this](const CombatFeedback& feedback) {
                CombatSound sound = CombatSound::Miss;
                switch (feedback.kind) {
                    case AttackKind::Weak: sound = CombatSound::Weak; break;
                    case AttackKind::Strong: sound = CombatSound::Strong; break;
                    case AttackKind::Critical:
                        sound = CombatSound::Critical;
                        m_session.emitCriticalHit(feedback.position);
                        break;
                    case AttackKind::Sweep:
                        sound = CombatSound::Sweep;
                        m_session.emitSweepAttack(feedback.position);
                        for (const auto& position : feedback.sweptPositions)
                            m_session.emitSweepAttack(position);
                        break;
                    case AttackKind::Miss: break;
                }
                m_audio.playCombat(sound);
                const float strength = feedback.damage > 0.0f
                    ? std::min(1.0f, .15f + feedback.damage * .06f) : .08f;
                m_window.gamepads().rumble(
                    strength, feedback.damage > 0.0f ? 85 : 40,
                    m_clientSettings.gamepadRumble);
            });
        m_session.setDefenseCallback(
            [this](const DamageOutcome& outcome) {
                if (!outcome.blocked) return;
                m_audio.playCombat(outcome.shieldBroken
                    ? CombatSound::ShieldBreak : CombatSound::ShieldBlock);
                m_window.gamepads().rumble(
                    outcome.shieldBroken ? .85f : .45f,
                    outcome.shieldBroken ? 220 : 120,
                    m_clientSettings.gamepadRumble);
            });
        m_sessionFeedback.gameplayAction = [this](bool use,ButtonAction action) {
            m_router.dispatchGameplayAction(use,action);
        };
        m_sessionFeedback.setRainVolume =
            [this](float volume) { m_audio.setRainVolume(volume); };
        m_sessionFeedback.playBlockInteraction=[this](bool metal,bool opening,bool button) {
            m_audio.playBlockInteraction(metal,opening,button);
        };
        m_sessionFeedback.playExperience = [this](bool levelUp){m_audio.playExperience(levelUp);};
        m_sessionFeedback.playWorkstation = [this](uint8_t kind){m_audio.playWorkstation(kind);};
        m_sessionFeedback.playFishing = [this](FishingEventKind kind) {
            switch (kind) {
                case FishingEventKind::Cast: m_audio.playFishing(FishingSound::Cast); break;
                case FishingEventKind::Splash: m_audio.playFishing(FishingSound::Splash); break;
                case FishingEventKind::Bite: m_audio.playFishing(FishingSound::Bite); break;
                case FishingEventKind::Reel: m_audio.playFishing(FishingSound::Reel); break;
                case FishingEventKind::Approach: break;
            }
        };
        m_sessionFeedback.playExplosion = [this](float pan, float gain) {
            m_audio.playExplosion(pan, gain);
        };
        m_sessionFeedback.playThunder = [this](float pan, float gain) {
            m_audio.playThunder(pan, gain);
        };
        m_sessionFeedback.rumble = [this](float strength, uint32_t duration) {
            m_window.gamepads().rumble(
                strength, duration, m_clientSettings.gamepadRumble);
        };
        m_sessionFeedback.playerDeathMessage = [this] {
            m_flow.showCommandMessage(m_ui.localization.text("message.player_died"));
        };
        m_sessionFeedback.playerDied = [this] {
            m_window.setCursorLocked(false);
        };
        m_sessionFeedback.sleepStarted = [this] {
            m_ui.activeMenu = std::make_unique<SleepMenu>(
                m_ui.menuCallbacks, m_ui.localization,
                m_session.activeDimension());
            m_window.setCursorLocked(false);
        };
        m_sessionFeedback.sleepEnded = [this] {
            if (m_flow.state() == GameState::Playing) {
                m_ui.activeMenu.reset();
                m_window.setCursorLocked(true);
            }
        };
        m_sessionFeedback.sleepBlocked = [this] {
            m_flow.showCommandMessage(
                m_ui.localization.text("message.sleep_blocked"));
        };
        m_sessionFeedback.dimensionLoading = [this] {
            m_flow.beginDimensionLoading();
        };
        m_sessionFeedback.autosaveMetadataError = [this] {
            m_flow.showCommandMessage(m_ui.localization.text("message.autosave_log"));
        };
        m_sessionFeedback.autosaveFlushError = [this] {
            m_flow.showCommandMessage(m_ui.localization.text("message.autosave_retry"));
        };
        m_session.setBedCallback([this](const glm::ivec3& bed) {
            const auto result = m_session.interactRestBlock(bed);
            if (result == GameSession::RestInteraction::SpawnSet) {
                m_flow.showCommandMessage(m_ui.localization.text("message.respawn_set"));
            } else if (result == GameSession::RestInteraction::Sleeping) {
                if (m_sessionFeedback.sleepStarted) m_sessionFeedback.sleepStarted();
            } else if (result == GameSession::RestInteraction::Blocked && m_sessionFeedback.sleepBlocked) {
                m_sessionFeedback.sleepBlocked();
            }
        });

        // ── Menu callbacks ────────────────────────────────────────────
        m_ui.menuCallbacks.canHostLan = [this] { return m_session.hasWorldStore() && !m_session.joiningLan(); };
        const auto showLan = [this](bool host) {
            if (!host) m_lanDiscovery.browse();
            LanMenuActions actions; actions.host = host;
            actions.rooms = [this] { return m_lanDiscovery.rooms(); };
            actions.refresh = [this] { m_lanDiscovery.stopBrowsing(); m_lanDiscovery.browse(); };
            actions.hosting = [this] { return m_session.hostingLan(); };
            actions.nickname = [this](const std::string& name) { return m_session.setLanNickname(name); };
            actions.status = [this] {
                if (!m_session.lanError().empty()) return m_session.lanError();
                if (m_session.hostingLan()) return m_ui.localization.format("lan.room_status", {std::to_string(m_session.lanPort()), std::to_string(m_session.lanGuestCount()+1)});
                if (!m_lanDiscovery.error().empty()) return m_ui.localization.format("lan.discovery_error", {m_lanDiscovery.error()});
                return m_ui.localization.text("lan.direct_hint");
            };
            actions.join = [this](const std::string& address, uint16_t port) {
                if (!m_flow.joinLanGame(address, port)) return false;
                m_lanDiscovery.stopBrowsing(); return true;
            };
            actions.open = [this](uint16_t port, size_t capacity) { return m_session.openLanRoom(port, capacity); };
            actions.close = [this] { m_session.closeLanRoom(); };
            actions.pvp = [this] { return m_session.lanPvpEnabled(); };
            actions.setPvp = [this](bool enabled) { m_session.setLanPvp(enabled); };
            actions.back = [this, host] {
                if (!host) m_lanDiscovery.stopBrowsing();
                m_flow.closeSubmenu();
            };
            m_flow.openSubmenu(std::make_unique<LanMenu>(
                std::move(actions), m_ui.localization, &m_clipboard, m_session.lanNickname()));
        };
        m_ui.menuCallbacks.onOpenLanJoin = [showLan] { showLan(false); };
        m_ui.menuCallbacks.onOpenLanHost = [showLan] { showLan(true); };
        m_ui.menuCallbacks.onOpenPlugins = [this] {
            m_flow.openSubmenu(std::make_unique<PluginMenu>(
                m_plugins, m_ui.localization, [this] { m_flow.closeSubmenu(); }));
        };
        m_ui.menuCallbacks.onOpenWorld = [this](const std::string& id) {
            try {m_flow.startGame(id, false);} catch(const std::exception& error){LOG_ERROR(error.what());m_flow.showCommandMessage(error.what());}
        };
        m_ui.menuCallbacks.onBeginWorldRecovery = [this](const std::string& id,const std::string& token,bool keepBackup) {
            return m_session.beginWorldRecovery(id,token,keepBackup);
        };
        m_ui.menuCallbacks.onRefreshWorlds = [this]() {
            return m_session.listWorlds();
        };
        m_ui.menuCallbacks.onDeleteWorld = [this](const std::string& id) {
            try {
                return m_session.deleteWorld(id);
            } catch (const std::exception& error) {
                LOG_ERROR("Could not delete world '" << id << "': "
                          << error.what());
                return false;
            }
        };
        m_ui.menuCallbacks.onGenerationConfig=[this](const auto& g){m_session.setCreationGeneration(g);};
        m_ui.menuCallbacks.onCreateWorld =
            [this](const std::string& name, const std::string& seedText,
                   GameMode mode, WorldType worldType, bool cheatsEnabled) {
                uint64_t seed = 0;
                if (seedText.empty() || seedText == "-") {
                    std::random_device device;
                    std::mt19937_64 generator(device());
                    seed = generator();
                } else {
                    std::size_t consumed = 0;
                    try {
                        if (seedText.front() == '-') {
                            const int64_t signedSeed = std::stoll(seedText, &consumed, 10);
                            seed = static_cast<uint64_t>(signedSeed);
                        } else {
                            seed = std::stoull(seedText, &consumed, 10);
                        }
                    } catch (const std::exception&) {
                        LOG_WARN("Invalid seed '" << seedText << "'; using a random seed");
                        std::random_device device;
                        std::mt19937_64 generator(device());
                        seed = generator();
                    }
                    if (consumed != seedText.size())
                        LOG_WARN("Seed contained unused characters: " << seedText);
                }
                try {
                const std::string id = m_session.createWorld(
                    name.empty() ? m_ui.localization.text("menu.create.default_name") : name,
                    seed, mode, Difficulty::Normal, cheatsEnabled, worldType);
                m_flow.startGame(id, true);
                }catch(const std::exception& error){LOG_ERROR(error.what());m_flow.showCommandMessage(error.what());}
            };
        m_ui.performanceHud=[this](UIRenderer& ui,int w,int h){drawPerformance(ui,w,h);};
        m_ui.menuCallbacks.onResume = [this]() { m_flow.resume(); };
        m_ui.menuCallbacks.onBackToMenu = [this]() { m_flow.backToMainMenu(); };
        m_ui.menuCallbacks.onQuit = [this]() { m_running = false; };
        m_ui.menuCallbacks.onSettingsChanged = [this]() { applyClientSettings(); };
        m_ui.menuCallbacks.onOpenUrl = [this](const std::string& url) {
            (void)m_window.openUrl(url);
        };
        m_ui.menuCallbacks.onSleepAction = [this](int action) {
            if (action < 0 || action > 1) return;
            m_session.chooseSleepAction(
                static_cast<GameSession::SleepAction>(action),
                m_runtimeClock.now(), m_sessionFeedback);
        };

        m_ui.menuCallbacks.onBedTravel=[this](const std::string& key) {
            m_session.chooseBedTravel(key,m_runtimeClock.now(),m_sessionFeedback);
        };

        m_ui.menuCallbacks.onOpenSettings = [this] { openSettings(); };

        m_skins=std::make_unique<Skins::Library>(m_paths.dataRoot);
        m_session.setLocalSkin(m_skins->active());
        m_ui.menuCallbacks.onOpenSkins=[this] {
            m_flow.openSubmenu(std::make_unique<SkinMenu>(*m_skins,m_ui.localization,&m_clipboard,
                [this]{m_flow.closeSubmenu();},[this]{m_session.setLocalSkin(m_skins->active());},
                Platform::pickSkin));
        };

        // ── Show main menu ────────────────────────────────────────────
        m_flow.showMainMenu();

        m_lastFrameTick = m_runtimeClock.now();

        LOG_INFO("MinecraftC initialized");
    }

    void initializeUiGraphics() {
        m_ui.renderer.initialize(createVulkanUIBackend(
            *m_renderer, m_renderer->getBlockAtlasTexture(), m_paths.assetRoot));
    }

    void restoreGraphics() {
        m_graphicsResetPending = false;
        m_session.invalidateGpuMeshes();
        m_ui.renderer.resetGraphics();
        m_scene.resetGraphics();
        m_renderer->reinitialize(m_paths.assetRoot);
        m_renderer->setVisualQuality(m_clientSettings.visualQuality);
        m_renderer->setEnhancedVisualSettings(m_clientSettings.enhancedVisual);
        m_renderer->setLeafTransparency(m_clientSettings.transparentLeaves);
        m_session.initializeEntityModels(m_paths.assetRoot, *m_renderer);
        m_scene.restoreGraphics(*m_renderer, m_paths.assetRoot);
        initializeUiGraphics();
        m_session.restoreGpuMeshes(m_renderer.get());
        m_renderer->resize(m_window.width(), m_window.height());
        LOG_INFO("Graphics resources restored after device reset");
    }

    void applyClientSettings(bool persist = true) {
        m_clientSettings.validate();
        Config::RENDER_DISTANCE = m_clientSettings.renderDistance;
        Config::SMOOTH_LIGHTING = m_clientSettings.smoothLighting;
        Config::AUTO_JUMP = m_clientSettings.autoJump;
        m_session.setToggleSneak(m_clientSettings.toggleSneak);
        m_session.configureLod({
            m_clientSettings.lodEnabled,
            m_clientSettings.lodDistanceChunks,
            m_clientSettings.lodAggressiveness,
            m_clientSettings.lodPrecision});
        if (m_renderer) m_renderer->setVisualQuality(m_clientSettings.visualQuality);
        if (m_renderer) m_renderer->setEnhancedVisualSettings(
            m_clientSettings.enhancedVisual);
        if (m_renderer) m_renderer->setLeafTransparency(
            m_clientSettings.transparentLeaves);
        m_session.configureVisuals(
            m_clientSettings.enhancedVisual, m_clientSettings.visualQuality);
        m_audio.setVolumes(
            m_clientSettings.masterVolume / 100.0f,
            m_clientSettings.musicVolume / 100.0f,
            m_clientSettings.weatherVolume / 100.0f,
            m_clientSettings.soundEffectsVolume / 100.0f);
        if (persist && runningScene<0 && !m_clientSettings.save(m_paths.settingsFile()))
            LOG_WARN("Could not save client settings");
        if (m_clientSettings.controlMode == ControlMode::KeyboardMouse)
            m_router.releaseGameplayActions();
    }

    GameSession::SimulationStats sim;
    Perf::Report report;
    int scenario = 0, runningScene = -1;
    bool panel = false, reopen = false, finishRequested = false, interrupted = false;
    std::string perfMessage, testWorld;
    std::filesystem::path runRoot;
    glm::dvec3 origin{};
    uint64_t runTick = 0, runStart = 0, initialSubmission = 0, measureStart = 0, frames = 0;
    uint64_t workloadTicks() const {
        constexpr uint64_t ticks[]{100, 600, 1800}, longTicks[]{1200, 12000, 72000};
        return (scenario == 7 ? longTicks : ticks)[Perf::preset];
    }
    double initMs = 0, loadMs = 0, reopenMs = 0;
    bool measuring = false;
    ClientSettings originalSettings;
    Perf::Tick startupStamp = Perf::now();
    double startupMs = 0;
    std::string description() {
        return std::string(Config::GAME_VERSION) + " / " +
               (runningScene < 0 ? "Session" : Perf::scenes[runningScene]) + " / " +
               Perf::sizes[Perf::preset] + " / " + Perf::modes[Perf::level.load()] + " / platform " +
               std::to_string(int(currentDesktopPlatform())) + " / " + m_renderer->performanceDevice() +
               " / quality " + std::to_string(int(m_clientSettings.visualQuality)) + " / distance " +
               std::to_string(m_clientSettings.renderDistance) + " / LOD " +
               std::to_string(m_clientSettings.lodEnabled ? m_clientSettings.lodDistanceChunks : 0) +
               " / limit " + std::to_string(m_clientSettings.frameRateLimit) + " / startup ms " +
               std::to_string(startupMs) +
               (runningScene < 0
                    ? ""
                    : " / seed 4271 / create ms " + std::to_string(initMs) + " / load ms " +
                          std::to_string(loadMs) + " / reopen ms " + std::to_string(reopenMs) +
                          " / measured ms " +
                          std::to_string(measureStart ? double(Perf::now() - measureStart) / 1e6 : 0.) +
                          " / frames " + std::to_string(frames) + " / steps " + std::to_string(runTick) +
                          (interrupted ? " / interrupted" : " / completed"));
    }
    void exportReport() {
        try {
            const auto root = platform::sdl::reportDirectory(m_paths.dataRoot);
            std::filesystem::create_directories(root);
            const auto path = root / std::to_string(Perf::now());
            if (!std::filesystem::create_directory(path))
                throw std::runtime_error("Performance output already exists");
            report.save(path, description());
            LOG_INFO("Performance report: " + path.string());
            perfMessage = "Saved: performance/" + path.filename().string();
        } catch (const std::exception &e) {
            LOG_ERROR(e.what());
            perfMessage = "Report export failed";
        }
    }
    bool performanceAvailable() const {
        return !m_session.hostingLan() && !m_session.joiningLan() && runningScene < 0;
    }

    void openSettings(bool returningFromBenchmark = false) {
        const auto backdrop = m_flow.state() == GameState::Paused
            ? MenuBackdrop::World : MenuBackdrop::Blocks;
        std::function<void()> performance;
        if (performanceAvailable()) performance = [this] { openPerformance(); };
        auto menu = std::make_unique<SettingsMenu>(m_clientSettings,
            [this] { applyClientSettings(); },
            [this] { m_flow.closeSubmenu(); }, m_ui.localization,
            [this] { return m_renderer->voxelGiStatus(); }, backdrop, std::move(performance));
        if (returningFromBenchmark) menu->focusPerformance();
        m_flow.openSubmenu(std::move(menu));
    }

    void openPerformance() {
        if (!performanceAvailable()) return;
        perfMessage.clear();
        auto menu = std::make_unique<PerformanceMenu>();
        menu->status = [this] {
            return perfMessage.empty() ? std::string(Perf::modes[Perf::level.load()]) +
                                             (panel ? " | HUD on | " : " | HUD off | ") +
                                             Perf::scenes[scenario] + " | " + Perf::sizes[Perf::preset]
                                       : perfMessage;
        };
        {
            menu->add(m_ui.localization.text("perf.mode"), [this] {
                Perf::level = (Perf::level + 1) % 4;
                report.clear();
                perfMessage.clear();
            });
            menu->add(m_ui.localization.text("perf.hud"), [this] {
                panel = !panel;
                perfMessage.clear();
            });
            menu->add(m_ui.localization.text("perf.export"), [this] { exportReport(); });
            if (m_flow.state() == GameState::MainMenu) {
                menu->add(m_ui.localization.text("perf.next"), [this] {
                    scenario = (scenario + 1) % 8;
                    perfMessage.clear();
                });
                menu->add(m_ui.localization.text("perf.size"), [this] {
                    Perf::preset = (Perf::preset + 1) % 3;
                    perfMessage.clear();
                });
                menu->add(m_ui.localization.text("perf.run"), [this] {
                    m_flow.closeSubmenu();
                    startBenchmark();
                });
            }
        }
        menu->add(m_ui.localization.text("common.back"), [this] { m_flow.closeSubmenu(); });
        m_flow.openSubmenu(std::move(menu));
    }
    void startBenchmark() {
        originalSettings = m_clientSettings;
        runningScene = scenario;
        m_router.releaseGameplayActions();
        m_ui.stopBenchmark = [this] { interrupted = finishRequested = true; };
        runTick = 0;
        initMs = 0;
        frames = measureStart = 0;
        loadMs = reopenMs = 0;
        reopen = measuring = interrupted = finishRequested = false;
        report.clear();
        runRoot = m_paths.dataRoot / "performance" / "worlds" / std::to_string(report.start);
        try {
            if (scenario == 3) {
                constexpr int distances[]{10, 12, 16};
                m_clientSettings.renderDistance = distances[Perf::preset];
                m_clientSettings.lodEnabled = true;
                applyClientSettings(false);
            }
            std::filesystem::create_directories(runRoot.parent_path());
            if (!std::filesystem::create_directory(runRoot))
                throw std::runtime_error("Benchmark directory already exists");
            m_session.useBenchmarkCatalog(runRoot);
            testWorld = m_session.createWorld("Perf", 4271, GameMode::Creative, Difficulty::Normal, false);
            initMs = double(Perf::now() - report.start) / 1e6;
            runStart = Perf::now();
            m_flow.startGame(testWorld, true);
        } catch (const std::exception &e) {
            LOG_ERROR(e.what());
            interrupted = finishRequested = true;
        }
    }
    void driveBenchmark() {
        if (!startupMs)
            startupMs = double(Perf::now() - startupStamp) / 1e6;
        if (runningScene < 0) {
            if (Perf::automatic >= 0 && m_flow.state() == GameState::MainMenu) {
                scenario = Perf::automatic;
                startBenchmark();
            }
            return;
        }
        if (m_flow.state() == GameState::MainMenu || m_flow.state() == GameState::Paused ||
            m_window.shouldClose() || m_window.isMinimized())
            interrupted = finishRequested = true;
        if (finishRequested) {
            m_sessionFeedback.tickCommitted = {};
            m_session.benchmarkEndTick.reset();
            m_ui.stopBenchmark = {};
            exportReport();
            if (m_flow.state() != GameState::MainMenu)
                m_flow.backToMainMenu();
            try {
                if (!testWorld.empty() && !m_session.deleteWorld(testWorld))
                    LOG_WARN("Benchmark world retained in isolated catalog");
            } catch (const std::exception &e) {
                LOG_WARN(e.what());
            }
            if (!testWorld.empty()) {
                std::error_code cleanupError;
                std::filesystem::remove(runRoot, cleanupError);
                testWorld.clear();
            }
            m_session.useBenchmarkCatalog(m_paths.savesDirectory());
            m_clientSettings = originalSettings;
            applyClientSettings(false);
            runningScene = -1;
            report.clear();
            m_flow.showMainMenu();
            if (Perf::automatic >= 0)
                m_running = false;
            else {
                const auto result = perfMessage;
                openSettings(true);
                openPerformance();
                perfMessage = result;
            }
            return;
        }
        if (m_flow.state() != GameState::Playing)
            return;
        if (!measuring) {
            const double elapsed = double(Perf::now() - runStart) / 1e6;
            if (reopen)
                reopenMs = elapsed;
            else
                loadMs = elapsed;
            if (scenario == 0 && !reopen) {
                m_flow.backToMainMenu();
                reopen = true;
                runStart = Perf::now();
                m_flow.startGame(testWorld, false);
                return;
            }
            measuring = true;
            measureStart = Perf::now();
            origin = m_session.playerState().getPosition();

            m_session.setLocalControl(false);
            if (scenario != 0)
                report.clear();
            // Apply the next action once per completed tick, even during catch-up.
            m_session.benchmarkEndTick = m_session.performanceTick() + workloadTicks();
            m_sessionFeedback.tickCommitted = [this] { advanceWorkload(); };
            advanceWorkload();
        }
    }
    void advanceWorkload() {
        if (finishRequested)
            return;
        if (runTick >= workloadTicks()) {
            finishRequested = true;
            return;
        }
        m_session.benchmarkStep(scenario, 1 << Perf::preset, runTick++, origin);
    }
    void drawPerformance(UIRenderer &ui, int width, int height) {
        if (width < 64 || height < 140)
            return;
        if (runningScene >= 0) {
            const auto title = std::string(Perf::scenes[scenario]) + "  " +
                               std::to_string(runTick * 100 / workloadTicks()) + "%  |  " +
                               m_ui.localization.text("perf.stop");
            ui.drawRect(8, height - 36.f, 232, 28, glm::vec4(.025f, .065f, .10f, .92f));
            ui.renderText(title, 14, height - 28.f, .8f, glm::vec3(.8f, .96f, 1));
        }
        if (!panel || !Perf::level || report.rows.empty())
            return;
        const float w = std::min(340.f, width - 16.f), x = width - w - 8.f,
                    y = height - (runningScene >= 0 ? 154.f : 120.f);
        ui.drawRect(x, y, w, 112, glm::vec4(.025f, .065f, .10f, .92f));
        auto print = [&](const std::string &s, float offset) {
            ui.renderText(s, x + 8, y + offset,
                          std::min(.9f, (w - 16) / std::max(1.f, ui.measureText(s, 1).x)),
                          glm::vec3(.8f, .96f, 1));
        };
        const auto &v = report.rows.back().values;
        auto num = [](double d) {
            return d < 0 ? std::string("--")
                         : std::to_string(int(d * 10) / 10) + "." + std::to_string(int(d * 10) % 10);
        };
        double gpu = -1;
        for (auto it = report.rows.rbegin(); it != report.rows.rend() && it - report.rows.rbegin() < 8; ++it)
            if ((gpu = it->values[8]) >= 0)
                break;
        print(std::string(Perf::modes[Perf::level.load()]) + "   Frame " + num(v[0]) + "   GPU " + num(gpu) +
                  " ms",
              90);
        print("Sim " + num(v[4]) + "   Scene " + num(v[5]) + "   Queue " + num(v[14]), 71);
        print("RSS " + num(v[12]) + "   VMA " + num(v[13]) + " MiB" + (v[16] > 0 ? "   WAIT" : ""), 52);
        const size_t n = std::min(size_t(w - 16), report.rows.size());
        for (size_t i = 0; i < n; ++i) {
            float h = std::min(40.f, float(report.rows[report.rows.size() - n + i].values[0]));
            ui.drawRect(x + 8 + float(i), y + 6, 1, h, glm::vec4(.28f, .85f, .74f, 1));
        }
    }

    struct FrameContext {
        RuntimeClock::Tick started = 0;
        RuntimeClock::Tick now = 0;
        float dt = 0.0f;
        RuntimeClock::Tick elapsed = 0;
    };

    FrameContext beginFramePhases() {
        const RuntimeClock::Tick frameStarted = m_runtimeClock.now();
        const RuntimeClock::Tick now = frameStarted;
        const auto elapsed = RuntimeClock::elapsed(m_lastFrameTick, now);
        float dt = static_cast<float>(RuntimeClock::seconds(elapsed));
        m_lastFrameTick = now;
        dt = std::min(dt, 0.1f);
        m_ui.tick(dt);
        m_router.beginFrame(now, m_ui.commandOpen || (m_ui.containerOpen && m_ui.containerScreen.wantsTextInput()) ||
            (m_ui.activeMenu && m_ui.activeMenu->wantsTextInput()));
        return {frameStarted, now, dt, elapsed};
    }

    void updateFrameState(float dt, RuntimeClock::Tick now, RuntimeClock::Tick elapsed) {
        // ── Update ────────────────────────────────────────────────
        const auto oldEpoch = m_session.lanStreamEpoch();
        const bool wasReady = m_session.lanWorldReady();
        m_session.pollLan(RuntimeClock::seconds(now));
        if (m_session.hostingLan()) (void)m_lanDiscovery.advertise(m_session.lanAdvertisement());
        else m_lanDiscovery.stopAdvertising();
        m_lanDiscovery.poll(RuntimeClock::seconds(now));
        for (const auto& message : m_session.takeLanChat()) {
            if (message.kind == Lan::ChatKind::Message) m_flow.showCommandMessage(message.nickname.empty()?message.text:"<" + message.nickname + "> " + message.text);
            else m_flow.showCommandMessage(m_ui.localization.format(message.kind == Lan::ChatKind::Joined ? "lan.player_joined" : "lan.player_left", {message.nickname}));
        }
        if (m_session.lanConnectionFailed()) {
            const auto error = m_session.lanError(); m_flow.backToMainMenu();
            m_flow.showCommandMessage(m_ui.localization.format("lan.disconnected", {error})); return;
        }
        if (m_session.joiningLan() && m_session.lanWorldReady()) {
            m_ui.survivalInventory.setCreativeAccess(m_session.playerState().gameMode() == GameMode::Creative);
            if (!wasReady || oldEpoch != m_session.lanStreamEpoch()) m_flow.onWorldChanged();
        }
        if (m_window.isMinimized() && !m_session.hostingLan()) elapsed = 0;
        if (m_flow.state() != GameState::Playing || m_ui.inventoryOpen ||
            m_ui.commandOpen || m_session.isPlayerDead())
            m_session.cancelBowCharge();
        if (m_flow.state() == GameState::Playing) {
            if (m_ui.containerOpen && !m_ui.containerScreen.valid()) m_flow.closeInventory();
            if (m_ui.inventoryOpen && m_ui.survivalInventory.craftingTable() &&
                !m_session.inventoryWindowPending() &&
                m_session.inventoryWindow().kind != InventoryWindowKind::CraftingTable)
                m_flow.closeInventory();
            if (m_ui.tradeOpen && !m_ui.tradeScreen.valid(
                    m_session.playerState().getEyePosition(),
                    m_session.playerState().getForward()))
                m_flow.closeInventory();
            m_session.updatePlaying(
                dt, m_renderer.get(), m_sessionFeedback, !m_window.isMinimized(), elapsed);
            if (m_session.handleVoidFall(now, m_sessionFeedback)) return;
            m_scene.updateCamera(
                m_session.worldState(), m_session.presentedPlayer(), dt, m_session.isPlayerDead(),
                m_session.isSleeping(), m_session.sleepingBed(),
                m_session.sleepFacing(), m_session.sleepAnimationProgress(),m_session.cameraOffset(),m_session.cameraAngles());
        } else {
            if (m_session.hostingLan() || (m_session.joiningLan() && m_flow.state() == GameState::Paused))
                m_session.updatePlaying(dt, m_renderer.get(), m_sessionFeedback, false, elapsed);
            if (m_flow.state() == GameState::LoadingWorld) {
                const auto before = m_session.activeDimension();
                const bool ready = m_session.advanceLoading(m_renderer.get(), now);
                if (before != m_session.activeDimension()) m_flow.onWorldChanged();
                if (ready) m_flow.completeLoading();
            }
        }
    }

    void renderFrameScene(float dt, RuntimeClock::Tick now) {
        const bool showFirstPersonItem =
            m_flow.state() == GameState::Playing && !m_ui.inventoryOpen &&
            !m_ui.activeMenu;
        m_scene.render(
            m_session, *m_renderer, m_clientSettings, m_window,
            m_ui.localization, m_flow.state(), showFirstPersonItem, dt, now);
    }
    void renderFrameUi() {
        m_ui.render(
            m_session, m_clientSettings, m_inputs, m_window, m_flow.state(),
            m_scene.perspective != CameraPerspective::ThirdPersonFront);
    }
    uint64_t workEnd=0;
    void finishFramePhases(RuntimeClock::Tick frameStarted) {
        m_renderer->endFrame();
        workEnd=Perf::now();
        m_runtimeClock.sleepUntil(frameStarted + RuntimeClock::fromSeconds(
            1.0 / static_cast<double>(m_clientSettings.frameRateLimit)));
        if (m_window.isKeyPressed(Key::F4) &&
            (m_inputs.keys[Key::LeftAlt] || m_inputs.keys[Key::RightAlt]))
            m_running = false;
    }

    bool runFrame() {
        if (m_window.shouldClose() || !m_running) return false;
        driveBenchmark();
        if(!m_running)return false;
        const FrameContext frame = beginFramePhases();
        Perf::Scope frameTrace{"frame"};
        if (m_window.isMinimized()) {
            m_session.setLocalControl(false);
            if (Plugins::runtimeFault().empty()) updateFrameState(frame.dt, frame.now, frame.elapsed);
            RuntimeClock::sleepMilliseconds(100);
            m_window.finishEventFrame();
            return !m_window.shouldClose() && m_running;
        }
        m_plugins.pollFaults();
        if (m_startup == Startup::Playing && runningScene<0) m_router.handleFrameInput(frame.dt);
        Perf::stageMs.fill(0);
        const auto updateStart=Perf::now();
        {
            Perf::Scope trace{"simulation"};
            if(Plugins::runtimeFault().empty())updateFrameState(frame.dt, frame.now, frame.elapsed);
        }
        if(!Plugins::runtimeFault().empty()) {
            if(m_flow.state()!=GameState::MainMenu)m_flow.abortPluginSession(Plugins::runtimeFault());
            m_plugins.discardOperations();
        } else if (!m_session.tickInProgress()) m_plugins.flushOperations();
        const auto sceneStart=Perf::now();
        {Perf::Scope trace{"scene"};renderFrameScene(frame.dt,frame.now);}
        const auto uiStart=Perf::now();
        {Perf::Scope trace{"ui"};renderFrameUi();}
        const auto presentStart=Perf::now();
        if(!Plugins::runtimeFault().empty()&&m_flow.state()!=GameState::MainMenu)m_flow.abortPluginSession(Plugins::runtimeFault());
        {Perf::Scope trace{"present + limiter"};finishFramePhases(frame.started);}
        if(runningScene>=0 && measuring)++frames;
        if(Perf::level && !m_session.joiningLan() && !m_session.hostingLan()) {
            const auto end=Perf::now();
            const auto stats=m_renderer->performanceStats();
            const auto gi=m_renderer->voxelGiStatus();
            if(gi.gpuTimingAvailable)report.timing(gi.gpuSampleId,gi.gpuFrameMs,
                gi.gpuInjectionMs,gi.gpuScreenMs,gi.gpuCompositeMs);
            const auto submission=m_renderer->submittedTimingId();
            const bool playing=m_flow.state()==GameState::Playing;
            const bool detailed=Perf::level>=2;
            if(!report.lastMemory || end-report.lastMemory>=500000000) {
                report.lastMemory=end;
                report.rss=processResidentBytes();
                report.gpu=m_renderer->allocatedBytes();
                sim=playing?m_session.simulationStats():GameSession::SimulationStats{};
            }
            const auto ms=[](uint64_t start,uint64_t stop){return double(stop-start)/1e6;};
            Perf::Sample sample{{ms(frame.started,end),ms(frame.started,workEnd),ms(workEnd,end),
                ms(frame.started,updateStart),ms(updateStart,sceneStart),ms(sceneStart,uiStart),
                ms(uiStart,presentStart),ms(presentStart,workEnd),-1,-1,-1,-1,
                report.rss?report.rss/1048576.:-1,report.gpu?report.gpu/1048576.:-1,
                double(m_session.pendingWork()),playing?double(m_session.performanceTick()):-1,
                playing?double(m_session.waitingForTerrain):-1,double(stats.drawCalls),stats.uploadBytes/1024.,
                detailed?stats.cpuWaitMs:-1,detailed?stats.cpuPrepareMs:-1,
                detailed?stats.cpuRecordMs:-1,detailed?stats.cpuSubmitMs:-1,
                double(Perf::level.load()),ms(report.start,end),
                submission!=initialSubmission?double(submission):-1,
                playing?double(m_session.worldDiagnostics().queuedUpdates()):-1,
                playing?double(sim.debt):-1,playing?sim.mspt:-1,playing?sim.tps:-1,
                playing?double(m_session.entityState().entities().size()):-1,
                playing?double(m_session.entityState().aiStats().activeSearches):-1,
                playing?double(m_session.entityState().aiStats().pathNodes):-1,
                playing&&runningScene>=0?m_session.playerState().getPosition().x:0,
                playing&&runningScene>=0?m_session.playerState().getPosition().z:0}};
            for(size_t i=0;i<Perf::stageMs.size();++i)
                sample.values[35+i]=playing&&detailed?Perf::stageMs[i]:-1;
            if(playing) {
                const size_t active=m_session.worldState().getActiveChunks().size();
                sample.values[44]=double(active);
                sample.values[45]=double(active)*Config::CHUNK_VOLUME*3./1048576.;
                sample.values[46]=double(m_session.worldPresentation().lodSubmissions().size());
            } else sample.values[44]=sample.values[45]=sample.values[46]=-1;
            sample.values[47]=runningScene>=0?double(runTick):-1;
            if(!playing || runningScene<0)sample.values[33]=sample.values[34]=Perf::missingPosition;
            report.add(sample,runningScene>=0);
            initialSubmission=submission;
        }
        m_window.finishEventFrame();
        return !m_window.shouldClose() && m_running;
    }
    void cleanup() {
        m_lanDiscovery.stopBrowsing(); m_lanDiscovery.stopAdvertising();
        if (m_startup == Startup::Playing) {
            if(runningScene>=0) {
                interrupted=true;
                m_sessionFeedback.tickCommitted={};
                exportReport();
            }
            if(!Plugins::runtimeFault().empty())m_session.abortPluginWorld();
            else {if (!m_savedForTermination) m_flow.saveCurrentWorld();m_session.leaveWorld();}
        }
        m_renderer->waitForStartupAtlas();
        m_plugins.shutdown();
        Debug::Log::shutdown();
        // Resources cleaned up by destructors
    }
};

std::unique_ptr<ApplicationHost> createGameApplication(RuntimePaths paths, bool safeMode) {
    auto app = std::make_unique<Application>(std::move(paths),safeMode);
    app->start();
    return app;
}
