#include "WorldRuntimeFixture.h"
#include "plugins/Runtime.h"
#include "TestSupport.h"
#include "app/GameSession.h"
#include "game/SaveStore.h"
#include "SessionScenario.h"
#include "plugins/PluginManager.h"
#include "app/GameScenePresenter.h"
#include "app/GameUiController.h"
#include "app/ApplicationInputController.h"
#include "core/Window.h"
#include "game/ClientSettings.h"
#include "core/Clipboard.h"
#include "renderer/backend/vulkan/VulkanDiagnostics.h"
#include "renderer/backend/vulkan/VulkanRenderer.h"
#include "renderer/backend/vulkan/VulkanUIRenderer.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <thread>

namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
class SmokeClipboard final : public platform::Clipboard {
public:
    bool writeText(std::string_view value) override { text = value; return true; }
    bool readText(std::string& value) override { value = text; return true; }
private:
    std::string text;
};
}
struct LanSmokeScenario {
    static bool netherTravel(GameSession& session);
    static void scene(GameSession& session) {
        SessionScenario::ensureWorld(session);
        SessionScenario::metadata(session,[](WorldMetadata& saved){saved.worldSpawn={0,0,0};});
        auto& world=SessionScenario::world(session);
        auto& entities=SessionScenario::entities(session);
        auto& player=SessionScenario::player(session);
        SessionScenario::context(session)->workers.waitIdle();
        world.setThreadPool(nullptr);
        for (int z = -2; z <= 2; ++z) for (int x = -2; x <= 2; ++x) {
            auto* chunk = WorldRuntimeFixture::chunk(world, x,z);
            for (int lz = 0; lz < 16; ++lz) for (int lx = 0; lx < 16; ++lx) chunk->setBlock(lx,0,lz,BlockId::GRASS);
            chunk->generated = true; chunk->lifecycle = Chunk::LifecycleState::Renderable;
        }
        world.streaming.update({.5,1.01,.5},0); entities.setNaturalSpawningEnabled(false);
        player.setPosition({.5,1.01,8.5}); player.setOrientation(180,0);
        session.inventory().slot(0) = {ItemId::DIAMOND_SWORD,1,0};
        WorldMetadata::PersistedEntity villager; villager.type = static_cast<uint8_t>(EntityType::Villager);
        villager.position = {-2,1.01,6.5}; villager.health = 20; villager.villager.profession = VillagerProfession::Farmer;
        entities.loadEntities({villager}); entities.spawnItem({2.5,1.3,6.5},{ItemId::EMERALD,2,0});
        if(!Plugins::content().blocks.empty()) {
            world.setBlock(1,1,5,Plugins::resolveBlock("official_content:crystal_block"));
        }
        SessionScenario::runtime(session,session.activeDimension()).daylight.setPhase(.25f);
    }
    static void serverTick(GameSession& session, float dt) { session.updatePlaying(dt,nullptr,{},false); }
    static bool moved(GameSession& session) {
        for(const auto& entry:session.roomRoster())if(entry.id) {
            uint32_t dimension=0;const auto* actor=session.pluginActor(entry.id,dimension);
            if(actor&&actor->getPosition().z>.75)return true;
        }
        return false;
    }
};

#include "NetherLanScene.h"

int main(int argc, char** argv) try {
    if (argc != 4 && argc != 5 && argc != 6 && argc != 7) { std::cerr << "Usage: vulkan_lan_smoke --host|--client|--debug <assets> <isolated-run-directory> [width height] [--plugins]\n"; return 2; }
    try {
        const bool pluginMode=(argc==5||argc==7)&&std::string(argv[argc-1])=="--plugins";
        const bool netherMode=(argc==5||argc==7)&&std::string(argv[argc-1])=="--nether";
        require((argc!=5&&argc!=7)||pluginMode||netherMode,"invalid smoke option");
        const int width = argc >= 6 ? std::stoi(argv[4]) : 960, height = argc >= 6 ? std::stoi(argv[5]) : 640;
        require(width >= 320 && width <= 1920 && height >= 320 && height <= 1080,"invalid smoke viewport");
        const std::string role = argv[1]; const auto assets = std::filesystem::absolute(argv[2]); const std::filesystem::path root = argv[3];
        std::filesystem::create_directories(root);
        std::unique_ptr<Plugins::PluginManager> plugins;
        if(pluginMode) {
            const auto data=root/(role=="--host"?"host":"client");std::filesystem::create_directories(data);
            {std::ofstream config(data/"plugins.json");config<<(role=="--host"?"{\"official_content\":true}":"{\"official_content\":true,\"official_atmosphere\":true}");}
            plugins=std::make_unique<Plugins::PluginManager>(RuntimePaths{assets,data});plugins->initialize();
        }
        Config::RENDER_DISTANCE = 2;
        const auto started = std::chrono::steady_clock::now();
        auto now = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(); };
        if (role == "--host") {
            ScenarioSession session(root / "host" / "saves"); session.configureLod({false,16,LodAggressiveness::PowerSaver,LodPrecision::Low});
            Plugins::contextProvider()=[&]{return session.pluginContext();};
            // The Nether fixture contains a piglin; the real simulation must
            // keep it instead of applying Peaceful's hostile-mob removal.
            const auto world = session.createWorld("Rendered LAN",42,GameMode::Survival,
                netherMode?Difficulty::Normal:Difficulty::Peaceful,true,WorldType::Superflat);
            session.startWorld(world,true,0); LanSmokeScenario::scene(session); session.setLanNickname("Host");
            require(session.openLanRoom(0,2,true),"listen room failed");
            { std::ofstream port(root / "port"); port << session.lanPort(); }
            double previous = now(); bool moved = false,transferred=false;
            while (now() < 90 && !std::filesystem::exists(root / "client-done")) {
                const double elapsed = now(); session.pollLan(elapsed);
                if(netherMode&&!transferred)transferred=LanSmokeScenario::netherTravel(session);
                if(netherMode&&transferred&&session.lanGuestCount()==0&&!std::filesystem::exists(root/"guest-left"))std::ofstream(root/"guest-left")<<"profile persisted";
                LanSmokeScenario::serverTick(session, static_cast<float>(std::clamp(elapsed - previous, 0.0, .05))); previous = elapsed;
                moved = moved || LanSmokeScenario::moved(session);
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
            }
            require(std::filesystem::exists(root / "client-done") && moved,"separate client did not complete authoritative movement/rendering");
            if(netherMode)require(transferred&&session.activeDimension()==DimensionId::Overworld,"native guest travel changed host dimension");
            session.closeLanRoom(); session.leaveWorld(); if(plugins)plugins->shutdown(); std::cout << "Separate host accepted and simulated client movement\n";
        } else if (role == "--client" || role == "--debug") {
            uint16_t port = 0;
            if (role=="--client") {
                std::ifstream input(root / "port"); input >> port;
                require(port != 0,"missing host port");
            }
            Window window(width,height,"MinecraftC LAN smoke",Window::SurfaceMode::Vulkan,false,false);
            VulkanRenderer renderer; renderer.initialize(window,assets); renderer.setVisualQuality(VisualQuality::Medium); renderer.setEnhancedVisuals(false);
            std::cout << VulkanDiagnostics::deviceDescription(renderer) << '\n';
            ScenarioSession session(root / "client" / "saves"); session.configureLod({false,16,LodAggressiveness::PowerSaver,LodPrecision::Low}); session.setLanNickname("Guest");
            session.initializeEntityModels(assets,renderer);
            Plugins::contextProvider()=[&]{return session.pluginContext();};
            GameScenePresenter presenter; presenter.initialize(renderer,assets);
            SmokeClipboard clipboard; GameUiController ui(session.inventory(),clipboard);ui.hotbar.setInventory(&session.inventory());
            ui.localization.load(assets);
            ui.renderer.setLocalization(ui.localization);
            ui.renderer.initialize(createVulkanUIBackend(renderer, renderer.getBlockAtlasTexture(), assets));
            ClientSettings settings; settings.renderClouds = netherMode; settings.guiScale = 1;
            if(plugins)plugins->operations.hudText=[&](float x,float y,const std::string& text,const glm::vec4& color){ui.renderer.renderTextAlpha(text,x,y,1,glm::vec3(color),color.a);};
            ApplicationInputController inputs;
            if (role=="--debug") {
                LanSmokeScenario::scene(session);
                auto& terrain=SessionScenario::world(session);
                auto& workers=SessionScenario::context(session)->workers;
                terrain.setThreadPool(&workers);
                terrain.setBlock(3,10,4,BlockId::SAND);
                const auto start=std::chrono::steady_clock::now();
                const auto& simulation=SessionScenario::runtime(session,session.activeDimension());
                const auto target=simulation.ticks+20;
                for (int i=1;i<=20;++i) {
                    std::this_thread::sleep_until(start+std::chrono::milliseconds(50*i));
                    session.updatePlaying(.05f,&renderer,{},false);
                }
                while(simulation.ticks<target && std::chrono::steady_clock::now()-start<std::chrono::seconds(60)) {
                    session.updatePlaying(0,&renderer,{},false);
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                require(simulation.ticks==target,"debug panel did not receive 20 committed simulation samples");
                const auto timing=session.simulationStats();
                require(timing.tps>0 && timing.tps<=20 && timing.p99>=timing.p95 &&
                        timing.p99>=timing.mspt,"invalid debug timing summary after streaming");
                workers.waitIdle();
                terrain.presentation.processCompletedMeshes(&renderer,64);
                for (int z=-1;z<=1;++z) for(int x=-1;x<=1;++x)
                    terrain.setBlock(16*x+4,4,16*z+2,BlockId::WATER);
                auto capture=[&](bool overlay) {
                    session.showSimulationStats=overlay;
                    window.finishEventFrame();
                    presenter.updateCamera(session.worldState(),session.playerState(),0,false);
                    VulkanDiagnostics::requestCapture(renderer);
                    presenter.render(session,renderer,settings,window,ui.localization,GameState::Playing,true,0,RuntimeClock{}.now());
                    ui.render(session,settings,inputs,window,GameState::Playing,true);
                    renderer.endFrame();
                    return VulkanDiagnostics::readCapture(renderer);
                };
                const auto hidden=capture(false);
                const auto shown=capture(true);
                require(shown.size()==size_t(width)*height*4 && hidden.size()==shown.size(),"debug readback failed");
                size_t changed=0;
                for (int y=10;y<100;++y) for (int x=10;x<std::min(480,width-10);++x) {
                    const auto i=size_t(y*width+x)*4;
                    if (std::abs(int(shown[i])-int(hidden[i]))>12) ++changed;
                }
                require(changed>5000,"simulation overlay was not visible");
                std::ofstream output(root/"simulation.ppm",std::ios::binary);
                output<<"P6\n"<<width<<' '<<height<<"\n255\n";
                for (size_t i=0;i<shown.size();i+=4)
                    output.write(reinterpret_cast<const char*>(shown.data()+i),3);
                require(bool(output),"simulation capture write failed");
                renderer.waitIdle(); ui.renderer.resetGraphics(); presenter.resetGraphics();
                session.invalidateGpuMeshes(); session.leaveWorld();
                std::cout<<"Simulation overlay changed "<<changed<<" pixels in the panel area\n";
                return 0;
            }
            require(session.joinLanRoom("::1",port,now()),"replica could not connect");
            int frames = 0; double previous = now(); bool loaded = false;
            while (now() < 75 && frames < 100) {
                window.finishEventFrame(); const double elapsed = now(); const float dt = static_cast<float>(std::clamp(elapsed - previous,.001,.05)); previous = elapsed;
                session.pollLan(elapsed); require(!session.lanConnectionFailed(),session.lanError().c_str());
                if (!session.lanWorldReady()) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
                if(session.worldLoadingPending())loaded=false;
                if (!loaded) {
                    loaded = session.advanceLoading(&renderer, RuntimeClock{}.now());
                    if(session.worldLoadingPending())loaded=false;
                if (!loaded) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
                }
                if(netherMode&&session.activeDimension()!=DimensionId::Nether){std::this_thread::sleep_for(std::chrono::milliseconds(5));continue;}
                session.setLocalControl(true); InputState movement;
                movement.setVirtual(InputAction::MoveForward,frames < 18 ? 1.0f : 0.0f); movement.update({});
                session.handleMovement(movement,dt); session.updatePlaying(dt,&renderer,{},true);
                presenter.updateCamera(session.worldState(),session.playerState(),dt,false);
                const bool capture = frames == 99; if (capture) VulkanDiagnostics::requestCapture(renderer);
                presenter.render(session,renderer,settings,window,ui.localization,GameState::Playing,true,dt,RuntimeClock{}.now());
                ui.render(session,settings,inputs,window,GameState::Playing,true); renderer.endFrame();
                if (capture) {
                    std::cout<<"capture frame="<<frames<<" dimension="<<uint32_t(session.activeDimension())
                        <<" remote="<<session.remotePlayers().size()<<" entities="<<session.entityState().entities().size()
                        <<" visible="<<presenter.visibleChunks.size()<<" roster="<<session.roomRoster().size()<<std::endl;
                    require(session.remotePlayers().size() == (netherMode?0u:1u) && session.entityState().entities().size() == 2 &&
                            !presenter.visibleChunks.empty() && session.roomRoster().size() == 2,"joined scene is missing replicated players/entities/terrain/roster");
                    if(netherMode)require(session.activeDimension()==DimensionId::Nether&&session.inventory().slot(0).id==ItemId::NETHERITE_SWORD&&session.inventory().slot(0).damage==17&&session.inventory().slot(0).count==1&&session.playerState().statusEffects().level(StatusEffectType::FireResistance)>0,"native dimension inventory/effects missing");
                    if(pluginMode)require(Plugins::runtimeFault().empty(),"plugin callbacks failed during Vulkan presentation");
                    if(pluginMode)require(session.worldState().getBlock(1,1,5)==Plugins::resolveBlock("official_content:crystal_block"),"plugin terrain missing from joined Vulkan scene");
                    const auto rgba = VulkanDiagnostics::readCapture(renderer); require(rgba.size() == static_cast<size_t>(width)*height*4,"invalid Vulkan capture");
                    std::ofstream output(root / "joined.ppm",std::ios::binary); output << "P6\n" << width << ' ' << height << "\n255\n";
                    for (size_t i = 0; i < rgba.size(); i += 4) output.write(reinterpret_cast<const char*>(rgba.data()+i),3);
                    require(bool(output),"capture write failed");
                }
                ++frames;
                if(netherMode&&frames==50) {
                    session.leaveWorld();const double deadline=now()+5;
                    while(!std::filesystem::exists(root/"guest-left")&&now()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    require(std::filesystem::exists(root/"guest-left"),"native disconnect profile was not persisted");
                    require(session.joinLanRoom("::1",port,now()),"native guest reconnect failed");loaded=false;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
            require(frames == 100,"joined Vulkan scene timed out");
            renderer.waitIdle(); ui.renderer.resetGraphics(); presenter.resetGraphics(); session.invalidateGpuMeshes(); session.leaveWorld(); if(plugins)plugins->shutdown();
            { std::ofstream done(root / "client-done"); done << "100 joined Vulkan frames\n"; }
            std::cout << "Guest rendered replicated host, villager, item, terrain and global roster\n";
        } else throw std::runtime_error("unknown smoke role");
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
} catch (...) {
    return TestSupport::reportUnhandledException(__FILE__);
}
