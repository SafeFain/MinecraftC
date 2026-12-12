#include "TestSupport.h"
#include "core/RuntimeClock.h"
#include "core/Window.h"
#include "model/ModelRenderer.h"
#include "entity/EntityModelRegistry.h"
#include "renderer/NetherEnvironment.h"
#include "plugins/official_heaven/HeavenEnvironment.h"
#include "renderer/backend/vulkan/VulkanDiagnostics.h"
#include "renderer/backend/vulkan/VulkanRenderer.h"
#include "world/ChunkStore.h"
#include "world/WorldLighting.h"
#include "world/ChunkMesh.h"
#include "world/ChunkMeshBuilder.h"

#include <glm/gtc/constants.hpp>

#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>

namespace {
struct Options {
    int width=2560, height=1440, frames=600, warmup=120;
    std::filesystem::path assets, output;
    std::string scene="all", tier="all";
    bool reference=false, cycle=false, worldLight=false, captureOnly=false;
    std::string disable;
};
struct Scene { const char* name; glm::vec3 camera, target; };
const std::array<Scene,3> outdoorScenes{{
    {"shore",{8,68,-8},{5,64,7}},
    {"grove",{-9,67,-7},{-8,66,4}},
    {"ridge",{15,75,-20},{-7,71,22}}
}};
const std::array<Scene,15> reviewScenes{{
    {"clouds",{0,127,0},{0,195,55}},
    {"deep",{8,66,-4},{8,63,18}},
    {"pasture",{-8,66.65f,-5},{-8,66,1}},
    {"estuary",{8,69,-8},{7,67,48}},
    {"waterfall",{10,66,1},{8,66,10}},
    {"dawn",{-15,70,-9},{26,72,8}},
    {"dusk",{26,70,-9},{-20,72,6}},
    {"night",{8,68,-8},{5,64,7}},
    {"rain",{-9,67,-7},{-8,66,4}},
    {"storm",{15,75,-20},{-7,71,22}},
    {"snow",{15,75,-20},{-7,71,22}},
    {"overhead",{10,82,3},{10,62,6}},
    {"submerged",{11,62,6},{11,64,15}},
    {"nether",{8,68,-8},{5,64,7}},
    {"heaven",{15,75,-20},{-7,71,22}}
}};
const std::array<Scene,3> scenes{{
    {"colored-room",{8,69,-6},{8,67,12}},
    {"cave-entry",{8,70,-16},{8,67,12}},
    {"thin-wall",{21,69,2},{21,67,14}}
}};
struct Tier { const char* name; VisualQuality quality; bool gi; };
const std::array<Tier,7> tiers{{
    {"low",VisualQuality::Low,false},
    {"medium",VisualQuality::Medium,false},
    {"high",VisualQuality::High,false},
    {"very-high-off",VisualQuality::VeryHigh,false},
    {"very-high",VisualQuality::VeryHigh,true},
    {"ultra-off",VisualQuality::Ultra,false},
    {"ultra",VisualQuality::Ultra,true}
}};

double percentile(std::vector<double> values, double fraction) {
    if(values.empty())return -1;
    std::sort(values.begin(),values.end());
    return values[size_t(std::ceil(fraction*values.size()))-1];
}

// A small articulated-looking silhouette exercises model instancing and contact.
model::ModelHandle animal(VulkanRenderer& renderer) {
    auto asset=std::make_shared<model::ModelAsset>();
    asset->materials.emplace_back();
    asset->materials.back().baseColor={.72f,.51f,.34f,1};
    asset->materials.back().doubleSided=true;
    model::Primitive p; p.material=0;
    auto box=[&](glm::vec3 center,glm::vec3 half){
        for(int f=0;f<6;++f){
            const int axis=f/2;
            glm::vec3 n(0); n[axis]=f%2?1.f:-1.f;
            auto start=uint32_t(p.vertices.size());
            for(int j=0;j<4;++j){
                glm::vec3 d=n;
                d[(axis+1)%3]=(j&1)?1.f:-1.f;
                d[(axis+2)%3]=(j&2)?1.f:-1.f;
                model::Vertex v;v.normal=n;v.position=center+half*d;p.vertices.push_back(v);
            }
            for(unsigned i:{0u,1u,2u,2u,1u,3u})p.indices.push_back(start+i);
        }
    };
    box({0,.83f,0},{.43f,.38f,.67f});
    box({0,1.05f,-.68f},{.29f,.3f,.3f});
    for(int i:{-1,1})for(int j:{-1,1})box({i*.28f,.25f,j*.44f},{.11f,.25f,.11f});
    asset->primitives.push_back(std::move(p));
    asset->nodes.emplace_back();asset->nodes.back().primitives={0};asset->sceneRoots={0};
    return renderer.modelRenderer().upload(asset);
}

void run(const Options& o, const Scene& scene, const Tier& tier, std::ofstream& summary) {
    Window window(o.width,o.height,"MinecraftC GI benchmark",Window::SurfaceMode::Vulkan,false,false);
    VulkanRenderer renderer; renderer.initialize(window,o.assets);
    renderer.setVisualQuality(tier.quality);
    EnhancedVisualSettings settings;
    settings.enabled=tier.quality!=VisualQuality::Low&&tier.quality!=VisualQuality::Medium;
    settings.gi.enabled=tier.gi;
    settings.gi.distance=tier.quality==VisualQuality::Ultra?256:128;
    settings.gi.temporalStability=tier.quality==VisualQuality::Ultra?100:75;
    const std::string view=scene.name;
    const bool outdoor=std::none_of(scenes.begin(),scenes.end(),
        [&](const Scene& s){return view==s.name;});
    bool clouds=outdoor&&tier.quality!=VisualQuality::Low&&view!="nether";
    const auto shadowsFor=[](VisualQuality quality) {
        if(quality==VisualQuality::Low)return ShadowQuality::Off;
        if(quality==VisualQuality::Medium)return ShadowQuality::Low;
        if(quality==VisualQuality::High)return ShadowQuality::Medium;
        return ShadowQuality::High;
    };
    auto shadow=o.disable=="shadow"?ShadowQuality::Off:shadowsFor(tier.quality);
    if(outdoor){
        VulkanDiagnostics::setSceneTime(renderer,42.f);
        renderer.setLeafTransparency(settings.enabled);
        settings.bloom=o.disable!="bloom";
        settings.atmosphere=o.disable!="atmosphere";
        settings.ambientOcclusion=o.disable!="ao";
        settings.lightShafts=o.disable!="shafts";
        settings.reflections=o.disable!="reflection";
    }
    renderer.setEnhancedVisualSettings(settings);
    if(o.reference){
        auto config=voxelGiConfig(tier.quality,settings);
        config.temporalReuse=false; config.emptySpaceSkipping=false;
        VulkanDiagnostics::configureDiagnostic(renderer,config);
    }
    ChunkStore store;
    std::vector<Chunk*> chunks;
    for(int z=-2;z<=2;++z)for(int x=-2;x<=2;++x)chunks.push_back(store.get(x,z));
    const auto source=[&](int x,int z)->Chunk* {
        // The estuary repeats along Z. Give the mesher matching neighbours
        // so it does not emit a vertical water face at each strip boundary.
        if(view=="estuary")z=voxelGiPositiveMod(z+32,80)-32;
        const int cx=voxelGiFloorDiv(x,16),cz=voxelGiFloorDiv(z,16);
        return cx>=-2&&cx<=2&&cz>=-2&&cz<=2?chunks[size_t(cx+2+(cz+2)*5)]:nullptr;
    };
    const auto put=[&](int x,int y,int z,BlockId id){
        source(x,z)->setBlock(voxelGiPositiveMod(x,16),y,voxelGiPositiveMod(z,16),id);
    };
    if(outdoor){
        const BlockId liquid=view=="nether"?BlockId::LAVA:BlockId::WATER;
        for(int z=-32;z<48;++z)for(int x=-32;x<48;++x){
            if(view=="deep"){
                // Steps reach beyond the eight water cells that extinguish direct sky.
                const int bed=63-std::clamp((z+2)/2,0,16);
                for(int y=46;y<=bed;++y)put(x,y,z,x<8?BlockId::SAND:BlockId::STONE);
                for(int y=bed+1;y<=63;++y)put(x,y,z,liquid);
                continue;
            }
            if(view=="estuary"){
                // Match the banks across repeated 80-block strips.
                const float bend=std::sin(float(z+32)*glm::two_pi<float>()/80.f);
                const int bank=std::abs(x-8-int(4*bend))-10;
                const int h=std::clamp(63+bank+int(std::max(0,bank-3)*bend*.43f),55,88);
                for(int y=53;y<=h;++y)put(x,y,z,h<67?BlockId::SAND:BlockId::STONE);
                for(int y=h+1;y<=63;++y)put(x,y,z,liquid);
                continue;
            }
            const int h=z>25?65+int((z-25)*(.56+.35*std::sin(x*.25))):
                (x>=0&&x<27&&z>-4&&z<22?63-std::min({x,26-x,z+3,22-z,8}):64);
            for(int y=53;y<=h;++y)put(x,y,z,h>67?BlockId::STONE:
                x>=-3&&x<=28&&z<=24?BlockId::SAND:BlockId::GRASS);
            if(view=="snow")put(x,h,z,BlockId::SNOW);
            if(view=="nether")put(x,h,z,BlockId::NETHERRACK);
            for(int y=h+1;y<=63;++y)put(x,y,z,liquid);
        }
        if(view=="waterfall"){
            for(int y=55;y<=70;++y){
                for(int x=2;x<=15;++x)put(x,y,12,BlockId::STONE_BRICKS);
                for(int z=6;z<12;++z)put(2,y,z,BlockId::BRICKS);
                if(y>=64)for(int x=6;x<=9;++x)put(x,y,11,BlockId::WATER);
                if(y<=66)for(int x=11;x<=13;++x)put(x,y,7,BlockId::GLASS);
            }
        }
        if(view!="estuary"&&view!="deep")for(int z=3;z<=23;z+=7)for(int x=-23;x<-2;x+=7){
            for(int i=-2;i<=2;++i)for(int j=-2;j<=2;++j)for(int h=69;h<=71;++h)
                if(std::abs(i)+std::abs(j)+h-69<5)put(x+i,h,z+j,BlockId::LEAVES);
            for(int y=65;y<70;++y)put(x,y,z,BlockId::WOOD);
        }
    }else{
        for(int z=-24;z<=32;++z)for(int x=-24;x<=32;++x)put(x,64,z,BlockId::WHITE_TERRACOTTA);
        for(int y=65;y<=74;++y)for(int z=0;z<=16;++z){
            put(1,y,z,BlockId::RED_WOOL); put(15,y,z,BlockId::BLUE_WOOL);
        }
        for(int x=1;x<=15;++x)for(int y=65;y<=74;++y)put(x,y,16,BlockId::STONE);
        for(int x=1;x<=15;++x)for(int z=0;z<=16;++z)put(x,74,z,BlockId::STONE);
        for(int x=18;x<=25;++x)for(int y=65;y<=72;++y)put(x,y,12,BlockId::STONE);
        put(4,66,10,BlockId::TORCH); put(12,66,10,BlockId::STAR_CRYSTAL);
        put(21,67,15,BlockId::STAR_CRYSTAL); // hidden by a one-block wall
    }
    if(o.worldLight){
        // Real opaque cells have zero internal sky light. Keep the original
        // synthetic fields as a separate control for historical comparisons.
        for(auto* c:chunks)c->generated=true;
        WorldLighting(store).rebuild();
    }else for(auto& c:chunks)for(int y=Config::WORLD_MIN_Y;y<=(outdoor?90:76);++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x){
        const int wx=c->cx*16+x,wz=c->cz*16+z;
        const bool roof=!outdoor&&wx>=1&&wx<=15&&wz>=0&&wz<=16&&y<=74;
        const int sky=view=="deep"
            ? std::max(0,15-std::max(0,64-y)*getLightDampening(BlockId::WATER))
            : roof?5:15;
        c->setSkyLight(x,y,z,static_cast<uint8_t>(sky));
        const int torch=std::abs(wx-4)+std::abs(y-66)+std::abs(wz-10);
        const int crystal=std::abs(wx-12)+std::abs(y-66)+std::abs(wz-10);
        c->setBlockLight(x,y,z,outdoor?0:uint8_t(std::max(0,12-std::min(torch,crystal))));
    }
    const auto block=[&](int x,int y,int z){
        const auto* c=source(x,z);
        return c&&Config::isValidWorldY(y)?c->getBlock(voxelGiPositiveMod(x,16),y,voxelGiPositiveMod(z,16)):BlockId::AIR;
    };
    const auto light=[&](int x,int y,int z){
        const auto* c=source(x,z);
        if(!c||!Config::isValidWorldY(y))return LightSample{15,0};
        return LightSample{c->getSkyLight(voxelGiPositiveMod(x,16),y,voxelGiPositiveMod(z,16)),
                           c->getBlockLight(voxelGiPositiveMod(x,16),y,voxelGiPositiveMod(z,16))};
    };
    std::vector<ChunkMesh> meshes(chunks.size());
    for(size_t i=0;i<chunks.size();++i){
        std::vector<uint16_t> blocks; std::vector<uint8_t> lights;
        chunks[i]->copyRawState(blocks,lights);
        int maximum[16][16]{};
        meshes[i].build(chunks[i]->cx*16,chunks[i]->cz*16,blocks.data(),maximum,block,light);
        if(!meshes[i].empty())renderer.uploadChunkMesh(meshes[i]);
    }
    DayNightCycle cycle;
    std::vector<ShadowChunkSubmission> casters;
    model::ModelHandle actor;
    std::unique_ptr<EntityModelRegistry> animals;
    constexpr std::array species{EntityType::Cow,EntityType::Sheep,EntityType::Pig};
    if(view=="pasture"){
        animals=std::make_unique<EntityModelRegistry>();
        animals->loadAll(o.assets);
        animals->uploadAll(renderer.modelRenderer());
        for(size_t i=0;i<species.size();++i){
            if(animals->definition(species[i]).usesPlaceholder)
                throw std::runtime_error("missing animal in pasture fixture");
            animals->setLocomotion(species[i],i+1,1.5f);
        }
    }
    if(outdoor){
        cycle.setPhase((view=="grove"||view=="clouds"||animals)?.13f:view=="dawn"?.02f:view=="dusk"?.48f:
                       view=="night"?.75f:.25f);
        if(!animals)actor=animal(renderer);
        for(size_t i=0;i<meshes.size();++i)if(!meshes[i].empty()){
            glm::vec3 at(chunks[i]->cx*16,0,chunks[i]->cz*16);
            casters.push_back({&meshes[i],glm::translate(glm::mat4(1),at),
                at+glm::vec3(0,52,0),at+glm::vec3(16,92,16)});
        }
    }
    auto environment=cycle.evaluate();
    if(view=="storm")environment=applyWeather(environment,1,1,.35f);
    if(view=="rain"||view=="snow")environment=applyWeather(environment,.85f,0,0);
    if(view=="heaven")environment=OfficialHeaven::environment(environment);
    if(view=="nether")environment=netherEnvironment(NetherGenerator(17),glm::dvec3(scene.camera));
    int tick=0;
    const auto vp=glm::perspective(glm::radians(70.0f),window.aspectRatio(),0.1f,512.0f)*
        glm::lookAt(scene.camera,scene.target,glm::vec3(0,1,0));
    const auto frame=[&]{
        renderer.beginFrame(); renderer.setEnvironment(environment,scene.camera);
        renderer.setViewProjection(vp);
        renderer.renderSky(environment,glm::inverse(vp),scene.camera,clouds);
        if(outdoor){
            if(clouds)renderer.renderClouds({0,scene.camera.y,0},vp,17,42.f,128);
            renderer.renderChunkShadows(shadow,
                glm::inverse(vp),glm::lookAt(scene.camera,scene.target,glm::vec3(0,1,0)),glm::dvec3(0),casters);
        }
        if(view=="estuary"){
            // Reuse shoreline materials across the near/far depth clear.
            for(bool translucent:{false,true})
                for(int strip=3;strip>=1;--strip)
                    for(const auto& c:casters){
                        const auto model=glm::translate(glm::mat4(1),glm::vec3(0,0,strip*80))*c.model;
                        renderer.renderLod(*c.mesh,model,vp,glm::vec4(0),0,288,translucent);
                    }
        }
        renderer.beginVoxelGiFrame(glm::dvec3(scene.camera),17);
        for(const auto& c:chunks)renderer.submitVoxelGiChunk(*c);
        renderer.endVoxelGiFrame();
        for(size_t i=0;i<meshes.size();++i)if(!meshes[i].empty())
            renderer.renderChunk(meshes[i],glm::translate(glm::mat4(1),glm::vec3(chunks[i]->cx*16,0,chunks[i]->cz*16)),vp);
        if(outdoor){
            auto sorted=casters;
            std::sort(sorted.begin(),sorted.end(),[&](const auto& l,const auto& r){
                return glm::distance(scene.camera,l.aabbMin)>glm::distance(scene.camera,r.aabbMin);
            });
            for(const auto& c:sorted)renderer.renderChunk(*c.mesh,c.model,vp,true);
            if(animals){
                animals->beginFrame();
                for(size_t i=0;i<species.size();++i){
                    const float phase=tick*.025f+i*1.2f;
                    const glm::dvec3 pos(-6.2-2.7*i+std::sin(phase),65,0.3+i*1.7);
                    animals->advance(species[i],i+1,1.f/60);
                    animals->queue(species[i],i+1,pos,{std::cos(phase),0,-.8f},17,
                        glm::dvec3(0),scene.camera,renderer.modelRenderer(),glm::vec3(1),{1,0});
                }
                animals->endFrame();
            }else for(int j=0;j<5;++j){
                model::ModelDraw d;
                d.model=actor;d.light={1,0};
                d.transform=glm::translate(glm::mat4(1),glm::vec3(-6.f-j*1.7f+std::sin(tick*.03f),65,j*2.f));
                renderer.modelRenderer().queue(d);
            }
            renderer.flushModels(vp);++tick;
        }
        PostProcessState post; post.environment=environment; post.inverseViewProjection=glm::inverse(vp);
        post.underwater=view=="submerged"?1.f:0.f;
        post.cameraPosition=scene.camera; post.sceneId=17; post.exposure=1;
        renderer.finishScene(post); renderer.endFrame();
    };
    if(o.cycle){
        // Change attachment counts, shadow resources and MSAA in one live
        // renderer. Restore the motion phase so the final readback can be
        // compared byte for byte with an independent launch on the same GPU.
        for(auto quality:VISUAL_QUALITY_ORDER){
            EnhancedVisualSettings next;
            next.enabled=quality!=VisualQuality::Low&&quality!=VisualQuality::Medium;
            next.gi.enabled=quality==VisualQuality::VeryHigh||quality==VisualQuality::Ultra;
            next.gi.distance=quality==VisualQuality::Ultra?256:128;
            renderer.setVisualQuality(quality);
            renderer.setEnhancedVisualSettings(next);
            renderer.setLeafTransparency(next.enabled);
            clouds=quality!=VisualQuality::Low;
            shadow=shadowsFor(quality);
            frame();
        }
        renderer.setVisualQuality(tier.quality);
        shadow=shadowsFor(tier.quality);
        auto custom=settings;
        custom.reflections=false;
        renderer.setEnhancedVisualSettings(custom);
        frame();
        renderer.setEnhancedVisualSettings(settings);
        tick=0;
    }
    int warmed=0;
    for(int i=0;i<o.warmup;++i){
        ++warmed;
        frame();
        if(o.captureOnly){
            const auto status=renderer.voxelGiStatus();
            if(!tier.gi || (status.sourceChunks==chunks.size() && !status.pendingSlices &&
                           !status.pendingCoarseChunks))break;
        }
    }
    if(o.captureOnly){
        // Same pose and history settling interval for paired on/off images.
        tick=114;
        for(int i=0;i<8;++i)frame();
    }
    if(tier.gi&&!renderer.voxelGiStatus().active)
        throw std::runtime_error("requested GI is unsupported or unavailable on this device");
    if(tier.gi&&(renderer.voxelGiStatus().pendingSlices||renderer.voxelGiStatus().pendingCoarseChunks))
        throw std::runtime_error("warmup did not converge; increase --warmup");
    const std::string name=std::string(scene.name)+"-"+tier.name+(o.reference?"-reference":"");
    std::ofstream metadata(o.output/(name+"-metadata.txt"));
    metadata << VulkanDiagnostics::deviceDescription(renderer) << "\n"
        << "world_light=" << o.worldLight << " gi_requested=" << tier.gi << " gi_active=" << renderer.voxelGiStatus().active << "\n"
        << "resolution=" << window.width() << 'x' << window.height() << "\n"
        << "warmup=" << warmed << " frames=" << o.frames << " exposure=1\n"
        << "reference=" << o.reference << " (reuse and hierarchical skipping disabled; same visual gains)\n"
        << "timestamps are delayed by frame fences; gpu_sample_id identifies their submission\n";
    metadata << "draws=" << renderer.performanceStats().drawCalls << " allocation_bytes="
             << VulkanDiagnostics::allocationBytes(renderer) << "\n";
    std::ofstream csv;
    if(!o.captureOnly)csv.open(o.output/(name+"-frames.csv"));
    if(!o.captureOnly)csv << "frame,cpu_frame_ms,cpu_cache_ms,cpu_coarse_ms,cpu_pack_ms,cpu_wait_ms,gpu_sample_id,gpu_frame_ms,gpu_inject_ms,gpu_screen_ms,gpu_composite_ms,upload_bytes,pending_slices,pending_coarse\n";
    std::vector<double> cpu,gpu,screen,injection,composite;
    uint64_t lastSample=0;
    for(int i=0;i<o.frames;++i){
        const auto start=RuntimeClock{}.now(); frame();
        const double elapsed=RuntimeClock::seconds(RuntimeClock::elapsed(start,RuntimeClock{}.now()))*1000;
        const auto s=renderer.voxelGiStatus(); const auto p=renderer.performanceStats();
        cpu.push_back(elapsed);
        const bool measured=s.gpuTimingAvailable&&s.gpuSampleId!=lastSample;
        csv << i << ',' << elapsed << ',' << s.cpuCacheMs << ',' << s.cpuCoarseMs << ',' << s.cpuPackMs << ',' << p.cpuWaitMs << ',';
        if(measured){
            lastSample=s.gpuSampleId; gpu.push_back(s.gpuFrameMs); screen.push_back(s.gpuScreenMs);
            injection.push_back(s.gpuInjectionMs); composite.push_back(s.gpuCompositeMs);
            csv << s.gpuSampleId << ',' << s.gpuFrameMs << ',' << s.gpuInjectionMs << ',' << s.gpuScreenMs << ',' << s.gpuCompositeMs;
        }else csv << ",,,,";
        csv << ',' << s.uploadedBytes << ',' << s.pendingSlices << ',' << s.pendingCoarseChunks << '\n';
    }
    VulkanDiagnostics::requestCapture(renderer); frame();
    const auto image=VulkanDiagnostics::readCapture(renderer);
    const bool highWide=tier.quality==VisualQuality::High&&window.width()*9==window.height()*16;
    if(view=="deep"&&highWide&&(o.disable.empty()||o.disable=="reflection")){
        // The submerged steps end at the frustum's view of open water. Both
        // stone and sand have the same incident sky on either side of that edge.
        const auto waterBand=[&](int xPercent,int yPercent){
            std::vector<double> samples;
            for(int y=window.height()*yPercent/100;y<window.height()*(yPercent+2)/100;++y)
                for(int x=window.width()*xPercent/100;x<window.width()*(xPercent+6)/100;++x){
                    const size_t k=4*(size_t(y)*window.width()+x);
                    samples.push_back((image.at(k+1)+image.at(k+2))/510.0);
                }
            return percentile(samples,0.5);
        };
        for(int x : {32,62}){
            const double covered=waterBand(x,68),open=waterBand(x,62);
            if(covered<0.29||std::abs(open-covered)>0.19)
                throw std::runtime_error("Deep water lost skylight at the bed boundary");
        }
    }
    if(view=="estuary"&&highWide&&o.disable.empty()&&window.height()>=360){
        // The first strip begins 56 blocks away. Scan the middle of the
        // channel for a one-row dip where MSAA resolves against cleared LOD.
        const auto row=[&](int y){
            double sum=0;
            const int left=window.width()*46/100,right=window.width()*54/100;
            for(int x=left;x<right;++x){
                const size_t k=4*(size_t(y)*window.width()+x);
                sum+=(image.at(k+1)+image.at(k+2))/510.0;
            }
            return sum/(right-left);
        };
        for(int y=window.height()*53/100;y<window.height()*55/100;++y)
            if(row(y)+0.09<std::min(row(y-2),row(y+2)))
                throw std::runtime_error("Dark water seam at the near/LOD transition");
    }
    std::ofstream ppm(o.output/(name+".ppm"),std::ios::binary);
    ppm << "P6\n" << window.width() << ' ' << window.height() << "\n255\n";
    for(size_t i=0;i<image.size();i+=4)ppm.write(reinterpret_cast<const char*>(image.data()+i),3);
    if(tier.gi){
        const auto effects=VulkanDiagnostics::readEffects(renderer);
        if(o.captureOnly){
            // Store the linear intermediate independently of the postprocessed PPM.
            std::ofstream raw(o.output/(name+"-effects.rgba32f"),std::ios::binary);
            raw.write(reinterpret_cast<const char*>(effects.data()),
                      static_cast<std::streamsize>(effects.size()*sizeof(float)));
            if(!raw)throw std::runtime_error("could not save GI intermediate");
        }
        glm::dvec3 mean(0); double peak=0; size_t lit=0;
        for(size_t i=0;i<effects.size();i+=4){
            const glm::dvec3 rgb(effects[i],effects[i+1],effects[i+2]); mean+=rgb;
            const double luminance=glm::dot(rgb,glm::dvec3(.2126,.7152,.0722));
            peak=std::max(peak,luminance); lit+=luminance>1e-5;
        }
        mean/=double(effects.size()/4);
        std::ofstream lighting(o.output/(name+"-lighting.csv"));
        lighting << "mean_r,mean_g,mean_b,peak_luminance,lit_pixels,total_pixels\n"
            << mean.r << ',' << mean.g << ',' << mean.b << ',' << peak << ',' << lit << ',' << effects.size()/4 << '\n';
        if(!lighting)throw std::runtime_error("could not save lighting metrics");
    }
    if(!o.captureOnly){
        summary << name << ',' << window.width() << ',' << window.height() << ',' << o.frames << ',' << gpu.size();
        for(const auto* series:{&cpu,&gpu,&screen,&injection,&composite})
            for(double f:{0.5,0.95,0.99})summary << ',' << percentile(*series,f);
        summary << '\n'; summary.flush();
        std::cout << name << ": CPU median=" << percentile(cpu,.5) << " GPU median=" << percentile(gpu,.5)
            << " screen median=" << percentile(screen,.5) << " ms (" << gpu.size() << " samples)\n";
    }
    if(!ppm||!metadata||(!o.captureOnly&&(!csv||!summary)))throw std::runtime_error("could not save benchmark evidence");
    renderer.waitIdle(); for(auto& m:meshes)if(m.gpuReady)renderer.releaseChunkMesh(m);
}
}

int main(int argc,char** argv)try {
    try{
        Options o;
        if(argc<3)throw std::runtime_error("usage: vulkan_gi_benchmark assets output [--width N --height N --frames N --warmup N --scene all|colored-room|cave-entry|thin-wall|outdoor|review|clouds|deep|shore|grove|ridge|estuary|waterfall|pasture --tier all|low|medium|high|very-high-off|very-high|ultra-off|ultra --world-light --capture-only --disable shadow|bloom|ao|shafts|reflection|atmosphere --reference --cycle]");
        o.assets=std::filesystem::absolute(argv[1]);o.output=std::filesystem::absolute(argv[2]);
        for(int i=3;i<argc;++i){
            const std::string key=argv[i];
            if(key=="--capture-only"){o.captureOnly=true;continue;}
            if(key=="--world-light"){o.worldLight=true;continue;}
            if(key=="--cycle"){o.cycle=true;continue;}
            if(key=="--reference"){o.reference=true;continue;}
            if(i+1>=argc)throw std::runtime_error("missing option value");
            const std::string value=argv[++i];
            if(key=="--disable")o.disable=value;
            else if(key=="--width")o.width=std::stoi(value);
            else if(key=="--height")o.height=std::stoi(value);
            else if(key=="--frames")o.frames=std::stoi(value);
            else if(key=="--warmup")o.warmup=std::stoi(value);
            else if(key=="--scene")o.scene=value;
            else if(key=="--tier")o.tier=value;
            else throw std::runtime_error("unknown option: "+key);
        }
        if(o.width<32||o.height<32||o.width>8192||o.height>8192||o.frames<1||o.warmup<1)
            throw std::runtime_error("invalid benchmark dimensions/counts");
        if(o.cycle&&(o.scene!="shore"||o.tier!="high"||o.reference||!o.disable.empty()))
            throw std::runtime_error("--cycle requires --scene shore --tier high without overrides");
        bool sceneFound=o.scene=="all",tierFound=o.tier=="all";
        for(const auto& s:scenes)sceneFound|=o.scene==s.name;
        for(const auto& t:tiers)tierFound|=o.tier==t.name;
        for(const auto& s:outdoorScenes)sceneFound|=o.scene==s.name||o.scene=="outdoor";
        for(const auto& s:reviewScenes)sceneFound|=o.scene=="review"||o.scene==s.name;
        if(!sceneFound||!tierFound)throw std::runtime_error("unknown scene/tier");
        std::filesystem::create_directories(o.output);
        if(o.captureOnly)o.frames=0;
        std::ofstream summary;
        if(!o.captureOnly){
            summary.open(o.output/"summary.csv");
            summary << "case,width,height,cpu_samples,gpu_samples";
            for(const auto* metric:{"cpu_frame","gpu_frame","gpu_screen","gpu_inject","gpu_composite"})
                for(const auto* p:{"median","p95","p99"})summary << ',' << metric << '_' << p << "_ms";
            summary << '\n';
            if(o.frames<600)std::cout << "Diagnostic run below 600 frames; not hardware performance acceptance.\n";
        }
        for(const auto& s:scenes)if(o.scene=="all"||o.scene==s.name)
            for(const auto& t:tiers)if(o.tier==t.name||(o.tier=="all"&&t.quality!=VisualQuality::Low&&t.quality!=VisualQuality::Medium))run(o,s,t,summary);
        for(const auto& s:outdoorScenes)if(o.scene=="outdoor"||o.scene==s.name)
            for(const auto& t:tiers)if(o.tier=="all"||o.tier==t.name)run(o,s,t,summary);
        for(const auto& s:reviewScenes)if(o.scene=="review"||o.scene==s.name)
            for(const auto& t:tiers)if(o.tier=="all"||o.tier==t.name)run(o,s,t,summary);
        return 0;
    }catch(const std::exception& e){std::cerr << "GI benchmark failed: " << e.what() << '\n';return 1;}
} catch (...) {
    return TestSupport::reportUnhandledException(__FILE__);
}
