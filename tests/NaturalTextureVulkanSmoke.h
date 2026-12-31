#pragma once
#include "world/ChunkMeshState.h"
#include "player/PlayerRenderer.h"
#include <chrono>
#include <cstdlib>
#include "renderer/backend/vulkan/VulkanUIRenderer.h"
#include "world/ChunkMesh.h"
#include "world/Chunk.h"
#include "world/WorldGenerator.h"
#include "world/ChunkMeshBuilder.h"

inline int naturalTextureVulkanSmoke(Window& window,VulkanRenderer& renderer,
                                     const std::filesystem::path& assets,bool natural) {
    const int width=window.width(),height=window.height();
    UIRenderer ui;
    ui.initialize(createVulkanUIBackend(renderer, renderer.getBlockAtlasTexture(), assets));
    EntityModelRegistry registry;registry.loadPlayer(assets,renderer.modelRenderer());
    PlayerRenderer player;player.bind(registry);
    HeldItemRenderer held;held.initialize(renderer,assets);
    std::vector<uint16_t> blocks(Config::CHUNK_VOLUME,0);
    int maxima[16][16]{};
    const std::array<BlockId,16> samples{{BlockId::GRASS,BlockId::DIRT,BlockId::STONE,BlockId::WOOD,
        BlockId::PLANKS,BlockId::COBBLESTONE,BlockId::IRON_ORE,BlockId::DIAMOND_ORE,
        BlockId::NETHERRACK,BlockId::BASALT,BlockId::SAND,BlockId::CRAFTING_TABLE,
        BlockId::LEAVES,BlockId::GLASS,BlockId::WATER,BlockId::LAVA}};
    auto put=[&](int x,int y,int z,BlockId id){blocks[x+z*16+Config::worldYToStorageY(y)*256]=uint16_t(id);maxima[x][z]=std::max(maxima[x][z],y);};
    for(int z=0;z<16;++z)for(int x=0;x<16;++x)put(x,0,z,BlockId::STONE);
    for(size_t i=0;i<samples.size();++i)for(int z=0;z<2;++z)for(int x=0;x<2;++x)
        put(1+int(i%4)*4+x,1,1+int(i/4)*4+z,samples[i]);
    ChunkMesh mesh;mesh.build(0,0,blocks.data(),maxima,[](int,int,int){return BlockId::AIR;},[](int,int,int){return LightSample{15,0};});
    if(!mesh.opaqueIndexCount||!mesh.translucentIndexCount||mesh.indexCount!=mesh.indices.size()||mesh.translucentIndexOffset!=mesh.opaqueIndexCount)
        throw std::runtime_error("Natural scene lost index-layer metadata");
    renderer.uploadChunkMesh(mesh);
    const std::vector<ItemId> items{ItemId::GRASS_BLOCK,ItemId::OAK_LOG,ItemId::STONE,ItemId::OAK_PLANKS,
        ItemId::COBBLESTONE,ItemId::DIAMOND_ORE,ItemId::NETHERRACK,ItemId::OAK_LEAVES,ItemId::GLASS,
        ItemId::DIAMOND,ItemId::IRON_INGOT,ItemId::DIAMOND_SWORD,ItemId::BREAD,ItemId::WHEAT,
        ItemId::BOW,ItemId::FISHING_ROD,ItemId::STAR_CRYSTAL,ItemId::CLOUDSTONE};
    bool closeUp=false;
    std::vector<double> gpuTimes;
    uint64_t previousSample=0;
    auto render=[&](int flags,float phase,bool distant,int frames=5){
        const glm::vec3 camera=closeUp?glm::vec3(10,7,16):distant?glm::vec3(29,24,38):glm::vec3(20,16,25);
        const auto vp=glm::perspective(glm::radians(55.f),window.aspectRatio(),.05f,128.f)*glm::lookAt(camera,glm::vec3(8,0,8),glm::vec3(0,1,0));
        DayNightCycle cycle;cycle.setPhase(phase);const auto env=cycle.evaluate();
        for(int frame=0;frame<frames;++frame) {
            renderer.beginFrame();renderer.setEnvironment(env,camera);renderer.setViewProjection(vp);
            renderer.renderSky(env,glm::inverse(vp),camera,false);
            if(flags&1)renderer.renderChunk(mesh,glm::mat4(1),vp);
            if(flags&16){renderer.beginTranslucent();renderer.renderChunk(mesh,glm::mat4(1),vp,true);renderer.endTranslucent();}
            if(flags&2)for(size_t i=0;i<items.size();++i)
                held.renderDropped({items[i],1,0},vp,{2+float(i%6)*2.1f,3.0f,2+float(i/6)*3},.2f,uint32_t(i),{1,0});
            if(flags&4)held.renderFirstPerson(player,{ItemId::DIAMOND_SWORD,1,0},{},0,1,window.aspectRatio(),glm::mat4(1));
            PostProcessState post;post.environment=env;post.inverseViewProjection=glm::inverse(vp);post.cameraPosition=camera;renderer.finishScene(post);
            if(flags&8){ui.beginUIFrame(width,height);ui.drawRect(16,16,float(width-32),110,{.08f,.09f,.10f,.94f});
                for(size_t i=0;i<items.size();++i)ui.drawItemIcon(24+float(i%18)*49,36,42,42,{items[i],1,0});ui.endUIFrame();}
            if(frame==frames-1)VulkanDiagnostics::requestCapture(renderer);
            renderer.endFrame();window.finishEventFrame();
            const auto stats=renderer.voxelGiStatus();
            if(frame>=8 && stats.gpuTimingAvailable && stats.gpuSampleId!=previousSample){
                gpuTimes.push_back(stats.gpuFrameMs);
                previousSample=stats.gpuSampleId;
            }
        }
        renderer.waitIdle();auto pixels=VulkanDiagnostics::readCapture(renderer);
        if(pixels.size()!=size_t(width)*height*4)throw std::runtime_error("Natural scene readback missing");
        return pixels;
    };
    const auto empty=render(0,.125f,false),opaque=render(1,.125f,false),terrain=render(17,.125f,false);
    if(empty==opaque)throw std::runtime_error("Natural terrain was not drawn");
    if(opaque==terrain)throw std::runtime_error("Natural translucent layer was not drawn");
    if(terrain==render(19,.125f,false))throw std::runtime_error("Natural dropped items were not drawn");
    if(terrain==render(21,.125f,false))throw std::runtime_error("Natural held tool was not drawn");
    auto save=[&](const std::string& name,const std::vector<uint8_t>& pixels){
        std::ofstream out(std::filesystem::temp_directory_path()/((natural?"natural-":"default-")+name+".ppm"),std::ios::binary);
        out.exceptions(std::ios::failbit|std::ios::badbit);
        out<<"P6\n"<<width<<' '<<height<<"\n255\n";
        for(size_t i=0;i<pixels.size();i+=4)out.write(reinterpret_cast<const char*>(pixels.data()+i),3);
    };
    // Isolate each consumer so a terrain override cannot hide missing UI/item
    // overrides. The runner compares these against an independent default run.
    save("background",empty);
    for(const auto& sample:std::array<std::pair<const char*,int>,5>{{
        {"opaque",1},{"translucent",16},{"dropped",2},{"held",4},{"ui",8}}})
        save(sample.first,render(sample.second,.125f,false));
    const auto day=render(31,.125f,false),night=render(31,.75f,false);
    if(day==night)throw std::runtime_error("Natural scene day/night identical");
    save("day",day);save("night",night);save("far",render(31,.125f,true));
    renderer.resize(width,height);renderer.suspendPresentation();renderer.resumePresentation();render(31,.125f,false);
    renderer.releaseChunkMesh(mesh);
    // Render identical geometry in a wet and a dry climate. Include a real
    // neighbor ring and a negative origin, unlike the isolated item board.
    const bool review=std::getenv("MINECRAFTC_NATURAL_REVIEW")!=nullptr;
    const bool baseline=review&&std::getenv("MINECRAFTC_NATURAL_BASELINE")!=nullptr;
    const bool enabled=natural&&!baseline;
    closeUp=true;
    if(enabled){
        auto generator=std::make_unique<WorldGenerator>(645108391);
        auto left=std::make_unique<Chunk>(-1,-1);
        auto right=std::make_unique<Chunk>(0,-1);
        ChunkMeshState leftMesh, rightMesh, reloadMesh;
        const auto* a=chunkClimate(leftMesh, *left,*generator);
        const auto* b=chunkClimate(rightMesh, *right,*generator);
        if(!a||!b||a!=chunkClimate(leftMesh, *left,*generator))
            throw std::runtime_error("Missing or uncached Overworld climate");
        for(int z=0;z<=16;++z){
            if(a->encode(16,180,float(z),1,0)!=b->encode(0,180,float(z),1,0))
                throw std::runtime_error("Climate seam at negative chunk boundary");
        }
        auto reload=std::make_unique<Chunk>(-1,-1);
        const auto* again=chunkClimate(reloadMesh, *reload,*generator);
        if(!again||a->encode(7,180,9,3,0)!=again->encode(7,180,9,3,0))
            throw std::runtime_error("Climate changed on reload");
        generator=std::make_unique<WorldGenerator>(645108391,WorldType::Normal,DimensionId::Nether);
        if(chunkClimate(leftMesh, *left,*generator))
            throw std::runtime_error("Overworld climate leaked into Nether");
    }
    bool borderStone=true;
    const auto sampleBlock=[&](int wx,int y,int wz){
        const int x=wx+16,z=wz+16;
        if(borderStone&&x==-1&&z==8&&y==0)return BlockId::STONE;
        if(x<0||z<0||x>=16||z>=16||y<0||y>=5)return BlockId::AIR;
        return static_cast<BlockId>(blocks[x+z*16+Config::worldYToStorageY(y)*256]);
    };
    auto build=[&](const SurfaceClimate* climate){
        mesh.build(-16,-16,blocks.data(),maxima,sampleBlock,
                   [](int,int,int){return LightSample{15,0};},climate);
    };
    SurfaceClimate wet,dry;
    for(auto& c:wet.corners)c={.94f,-.4f,0};
    for(auto& c:dry.corners)c={-.85f,.8f,0};
    for(int scene=0;scene<(review?5:1);++scene){
        std::fill(blocks.begin(),blocks.end(),0);
        for(int z=0;z<16;++z)for(int x=0;x<16;++x){
            maxima[x][z]=0;
            BlockId ground=x<6+(z%4==1)?BlockId::GRASS:x<9+(z%5<2)?BlockId::DIRT:
                x<13?BlockId::STONE:BlockId::SAND;
            if(scene==1)ground=BlockId::GRASS;
            if(scene==2)ground=BlockId::MOSS;
            if(scene==3)ground=x<8?BlockId::NETHERRACK:BlockId::BLACKSTONE;
            if(scene==4)ground=x<9?BlockId::AETHER_GRASS:BlockId::CLOUDSTONE;
            put(x,0,z,ground);
            if(z<5){
                const int height=1+(5-z)/2+(x%5==1);
                for(int y=1;y<=height;++y){
                    BlockId id=y==height?ground:BlockId::DIRT;
                    if(scene==0)id=x<6? id : x<10?BlockId::STONE:BlockId::DEEPSLATE;
                    if(scene==2)id=x%4==1?BlockId::WOOD:BlockId::PLANKS;
                    if(scene>=3)id=ground;
                    put(x,y,z,id);
                }
            }
        }
        const auto* active=enabled&&scene<3?&wet:nullptr;
        build(active);
        if(scene==0){
            bool boundary=false;
            for(const auto& v:mesh.vertices){
                if(v.face==0&&v.px==0&&v.pz==8&&v.alpha<0&&
                   ((static_cast<uint32_t>(-v.alpha)>>3)&7u)==3u)boundary=true;
            }
            if(boundary!=enabled)throw std::runtime_error("Natural cross-chunk edge mismatch");
            if(enabled){
                borderStone=false;
                build(active);
                for(const auto& v:mesh.vertices)
                    if(v.face==0&&v.px==0&&v.pz==8&&v.alpha<0&&
                        ((static_cast<uint32_t>(-v.alpha)>>3)&7u)!=0u)
                        throw std::runtime_error("Stale transition after neighbor edit");
                borderStone=true;
                build(active);
            }
        }
        if(review&&scene==0){
            std::vector<double> times;
            for(int i=0;i<31;++i){
                const auto start=std::chrono::steady_clock::now();
                build(active);
                times.push_back(std::chrono::duration<double,std::milli>(
                    std::chrono::steady_clock::now()-start).count());
            }
            std::sort(times.begin(),times.end());
            std::cout<<"Natural mesh ms "<<times[15]<<" vertices "<<mesh.vertices.size()<<'\n';
        }
        renderer.uploadChunkMesh(mesh);
        const auto pixels=render(1,.125f,false,review&&scene==0?80:5);
        const auto label="surface-"+std::to_string(scene);
        save(label,pixels);
        if(review&&scene==0){
            if(!gpuTimes.empty()){
                std::sort(gpuTimes.begin(),gpuTimes.end());
                std::cout<<"Natural GPU ms "<<gpuTimes[gpuTimes.size()/2]<<'\n';
            }
            closeUp=false;
            save("surface-far",render(1,.125f,true));
            closeUp=true;
        }
        renderer.releaseChunkMesh(mesh);
        if(scene==0){
            build(enabled?&dry:nullptr);
            renderer.uploadChunkMesh(mesh);
            const auto arid=render(1,.125f,false);
            if(enabled&&arid==pixels)throw std::runtime_error("Natural climate had no effect");
            save("surface-dry",arid);
            renderer.releaseChunkMesh(mesh);
        }
    }
    held.reset();
    std::cout<<(natural?"Natural":"Default")<<" textures Vulkan terrain/layers, cutout/fluid, UI, held/dropped and day/night readback passed\n";return 0;
}
