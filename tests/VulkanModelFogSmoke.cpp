#include "TestSupport.h"
#include "plugins/official_heaven/HeavenEnvironment.h"
#include "core/Window.h"
#include "model/ModelRenderer.h"
#include "entity/EntityModelRegistry.h"
#include "player/PlayerRenderer.h"
#include "entity/EntityManager.h"
#include "renderer/backend/vulkan/VulkanDiagnostics.h"
#include "renderer/backend/vulkan/VulkanRenderer.h"

#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <fstream>

namespace {
constexpr int width = 128;
constexpr int height = 128;
std::string controlCapture;

std::shared_ptr<model::ModelAsset> makeModel(model::AlphaMode mode) {
    auto asset = std::make_shared<model::ModelAsset>();
    model::Material material;
    material.baseColor = {0.12f, 0.32f, 0.06f, 1.0f};
    material.alphaMode = mode;
    material.doubleSided = true;
    asset->materials.push_back(material);
    model::Primitive primitive;
    primitive.material = 0;
    for (const glm::vec3 position : {glm::vec3(-1,-1,0), glm::vec3(1,-1,0),
                                   glm::vec3(1,1,0), glm::vec3(-1,1,0)}) {
        model::Vertex vertex;
        vertex.position = position;
        vertex.normal = {0,0,1};
        primitive.vertices.push_back(vertex);
    }
    primitive.indices = {0,1,2,0,2,3};
    asset->primitives.push_back(primitive);
    model::Node node;node.primitives={0};asset->nodes={node};asset->sceneRoots={0};
    return asset;
}

// Exercise the same PositionUv pipeline as world drops, including the opt-out
// for unlit previews. Keep the source white so multiplying light twice fails.
void droppedLightReadback(VulkanRenderer& renderer) {
    MeshData mesh;
    mesh.vertices={{{-1,-1,0},{}},{{1,-1,0},{}},{{1,1,0},{}},{{-1,1,0},{}}};
    mesh.indices={0,1,2,0,2,3};
    DrawCommand draw;
    draw.mesh=renderer.createMesh(mesh);
    TextureData source;
    source.width=source.height=1;
    source.pixels={255,255,255,255};
    MaterialDesc material;
    material.baseColorTexture=renderer.createTexture(source,{});
    material.backfaceCull=false;
    draw.material=renderer.createMaterial(material);
    const glm::vec3 eye(0,0,4);
    const auto vp=glm::perspective(glm::radians(60.f),1.f,.1f,64.f)*
        glm::lookAt(eye,glm::vec3(0),glm::vec3(0,1,0));
    const auto sample=[&](glm::vec2 local,bool firstPerson=false) {
        draw.worldLight=local;
        renderer.beginFrame();
        renderer.setEnvironment(RenderEnvironment{},eye);
        renderer.setViewProjection(vp);
        if(firstPerson){
            draw.viewProjection=glm::perspective(glm::radians(70.f),1.f,.05f,8.f);
            draw.useCustomViewProjection=true;
            draw.model=glm::translate(glm::mat4(1),glm::vec3(0,0,-2));
            renderer.beginViewModel(draw.viewProjection);
        }
        renderer.draw(draw);
        PostProcessState post;
        post.inverseViewProjection=glm::inverse(vp);
        post.cameraPosition=eye;
        renderer.finishScene(post);
        VulkanDiagnostics::requestCapture(renderer);
        renderer.endFrame();
        auto pixels=VulkanDiagnostics::readCapture(renderer);
        const size_t i=(height/2*width+width/2)*4;
        return glm::vec3(pixels.at(i),pixels.at(i+1),pixels.at(i+2));
    };
    const auto dark=sample({0,0}),day=sample({1,0}),torch=sample({0,1}),unlit=sample({-1,-1});
    if(dark.r>45||day.r<120||torch.r<180||torch.r<torch.b+25||unlit.b<200)
        throw std::runtime_error("world drop light or view model isolation failed");
    const auto handDark=sample({0,0},true),handDay=sample({1,0},true),handTorch=sample({0,1},true);
    if(handDark.r>45||handDay.r<120||handTorch.r<handTorch.b+25)
        throw std::runtime_error("first-person eye lighting is missing or applied twice");
    renderer.waitIdle();
    renderer.destroyMaterial(draw.material);
    renderer.destroyTexture(material.baseColorTexture);
    renderer.destroyMesh(draw.mesh);
}

glm::vec3 capture(VulkanRenderer& renderer, model::ModelHandle model,
                  const RenderEnvironment& environment, float altitude,
                  float cameraX = 0.0f, float distance = 4.0f) {
    const glm::vec3 camera(cameraX, altitude, distance);
    const auto vp = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 1024.0f) *
        glm::lookAt(camera, glm::vec3(cameraX, altitude, 0), glm::vec3(0,1,0));
    const auto frame = [&] {
        renderer.beginFrame();
        renderer.setEnvironment(environment, camera);
        renderer.setViewProjection(vp);
        model::ModelDraw draw;
        draw.model = model;
        // Scale the distant control to keep its screen footprint unchanged.
        draw.transform = glm::translate(glm::mat4(1), glm::vec3(cameraX, altitude, 0)) *
            glm::scale(glm::mat4(1), glm::vec3(distance / 4.0f));
        renderer.modelRenderer().queue(draw);
        renderer.flushModels(vp);
        renderer.endFrame();
    };
    for (int i = 0; i < 3; ++i) frame();
    VulkanDiagnostics::requestCapture(renderer);
    frame();
    const auto rgba = VulkanDiagnostics::readCapture(renderer);
    if (rgba.size() != width * height * 4)
        throw std::runtime_error("unexpected capture dimensions");
    if(!controlCapture.empty()) {
        std::ofstream ppm(controlCapture,std::ios::binary);
        ppm << "P6\n" << width << ' ' << height << "\n255\n";
        for(size_t i=0;i<rgba.size();i+=4) ppm.write(reinterpret_cast<const char*>(&rgba[i]),3);
        controlCapture.clear();
    }
    glm::vec3 color(0);
    for (int y = height/2-4; y < height/2+4; ++y)
        for (int x = width/2-4; x < width/2+4; ++x) {
            const size_t index = (y * width + x) * 4;
            color += glm::vec3(rgba[index], rgba[index+1], rgba[index+2]);
        }
    return color / 64.0f;
}
}

#include "VulkanModelBatchCases.h"

// Capture each native rig at rest, in motion and during a reaction using
// the gameplay pose and submission paths. Optional raw RGBA is row-major.
void nativeMobReadback(VulkanRenderer& renderer,const std::filesystem::path& root,const char* prefix) {
    EntityModelRegistry registry;
    registry.loadAll(root);
    registry.uploadAll(renderer.modelRenderer());
    constexpr int columns=6;
    constexpr int rows=42;
    std::vector<uint8_t> gallery(width*height*columns*rows*4);
    int index=0;
    for (int value=int(EntityType::Cow);value<=int(EntityType::Slime);++value) {
        const auto type=EntityType(value);
        if (type==EntityType::Arrow || type==EntityType::PrimedTnt ||
            type==EntityType::ExperienceOrb || nativeProjectile(type)) continue;
        const auto& def=registry.definition(type);
        if (def.usesPlaceholder || !def.graph->findAction("idle_variant"))
            throw std::runtime_error("missing native pose graph: "+def.filename.string());
        Entity e;
        e.id=uint64_t(value);
        e.type=type;
        e.behaviorSeed=unsigned(value);
        e.visual.grounded=true;
        const auto extent=def.asset->boundsMax-def.asset->boundsMin;
        const float radius=std::max({extent.x,extent.y,extent.z});
        const glm::vec3 center(0,extent.y*.5f,0);
        const bool resident=type==EntityType::Villager || type==EntityType::ZombieVillager;
        const int frames=resident ? 24 : 9;
        for (int frame=0;frame<frames;++frame) {
            EntityAppearanceState appearance;
            appearance.saddled=type==EntityType::Strider && frame!=0;
            if(resident && frame>=9) {
                appearance.profession=uint8_t((frame-9)%14);
                appearance.level=uint8_t(frame%5+1);
                appearance.juvenile=frame==23;
            }
            const float scale=appearance.juvenile?.5f:1.f;
            const int variant=frame<3 ? frame:0;
            e.behaviorSeed=unsigned(value);
            while(appearanceVariant(e.behaviorSeed)!=variant) ++e.behaviorSeed;
            const auto offset=frame==3 ? glm::vec3(0,0,-2) :
                              frame==4 ? glm::vec3(2,0,0) :
                              frame==5 ? glm::vec3(0,0,2) : glm::vec3(.82f,.4f,-1.92f);
            const float farDistance=(Config::RENDER_DISTANCE+.5f)*Config::CHUNK_SIZE_X+20;
            const float zoom=frame==8 ? farDistance/(radius*glm::length(offset)) : 1.f;
            const auto eye=center+radius*offset*zoom;
            const auto vp=glm::perspective(2*std::atan(std::tan(glm::radians(23.f))/zoom),1.f,.02f,farDistance+32)*
                glm::lookAt(eye,center,glm::vec3(0,1,0));
            if(frame==3) {
                e.visual.looking=false;
                e.locomotionVelocity={};
                e.visual.grounded=true;
                e.velocity={};
            }
            if(frame==7 && type==EntityType::Ghast) registry.playAction(type,e.id,"attack");
            if (frame==1) {
                e.visual.looking=true;
                e.visual.yaw=-.38f;
                e.locomotionVelocity.z=-1;
                if (jumpingCube(type)) { e.velocity.y=4; e.visual.grounded=false; }
            }
            if (frame==2) registry.playAction(type,e.id,"hurt");
            for (int n=0;n<12;++n) {
                e.ageSeconds+=1.f/60;
                registry.advance(type,e.id,1.f/60);
                registry.updateVisual(e,1.f/60);
            }
            renderer.beginFrame();
            RenderEnvironment environment;
            if(frame==6 || frame==7) {
                environment.ambientColor=glm::vec3(frame==6?.19f:0.f);
                environment.directColor=glm::vec3(0);
            }
            renderer.setEnvironment(environment,eye);
            renderer.setViewProjection(vp);
            registry.queue(type,e.id,e.position,e.facing,e.behaviorSeed,glm::dvec3(0),eye,
                           renderer.modelRenderer(),glm::vec3(1),{frame==7?0.f:1.f,0},false,scale,appearance);
            renderer.flushModels(vp);
            VulkanDiagnostics::requestCapture(renderer);
            renderer.endFrame();
            const auto pixels=VulkanDiagnostics::readCapture(renderer);
            if (pixels.size()!=width*height*4) throw std::runtime_error("missing native model capture");
            if (std::equal(pixels.begin(),pixels.end()-4,pixels.begin()+4))
                throw std::runtime_error("blank native model capture: "+def.filename.string());
            if(frame==7) {
                bool luminous=false;
                for(size_t p=0;p<pixels.size();p+=4)
                    if(std::max({pixels[p],pixels[p+1],pixels[p+2]})>96) luminous=true;
                const bool expected=type==EntityType::Blaze || type==EntityType::MagmaCube ||
                    type==EntityType::Spider || type==EntityType::Enderman || type==EntityType::Ghast;
                if(expected!=luminous) throw std::runtime_error("dark emission mismatch: "+def.filename.string());
            }
            const int tile=frame<9 ? index+frame*24 :
                216+(type==EntityType::Villager ? 0:18)+frame-9;
            for (int y=0;y<height;++y)
                std::copy_n(pixels.begin()+y*width*4,width*4,
                    gallery.begin()+((tile/columns*height+y)*columns+tile%columns)*width*4);
        }
        ++index;
    }
    if (index!=23) throw std::runtime_error("native model count");
    if (prefix) {
        std::ofstream output(std::string(prefix)+".mobs.rgba",std::ios::binary);
        output.write(reinterpret_cast<const char*>(gallery.data()),std::streamsize(gallery.size()));
    }
}

// Empty hands have no basic mesh submissions. They must still start a view pass,
// clear world depth and receive eye lighting without inheriting altitude fog.
void playerReadback(VulkanRenderer& renderer, const std::filesystem::path& root) {
    EntityModelRegistry registry;
    registry.loadPlayer(root,renderer.modelRenderer());
    PlayerRenderer player;
    player.bind(registry);
    const auto projection=glm::perspective(glm::radians(70.f),1.f,.05f,8.f);
    const auto arm=glm::translate(glm::mat4(1),glm::vec3(0,0,-1)) *
                   glm::scale(glm::mat4(1),glm::vec3(.2f,.72f,.2f));
    const auto sample=[&](float altitude, float sky, bool occluder) {
        const glm::vec3 camera(20,altitude,40);
        const auto vp=projection*glm::translate(glm::mat4(1),-camera);
        renderer.beginFrame();
        renderer.setEnvironment(RenderEnvironment{},camera);
        renderer.setViewProjection(vp);
        if (occluder) {
            // A second player fills the center at a shallower depth.
            player.renderThirdPerson(renderer,glm::dvec3(camera)+glm::dvec3(0,-1,-.5),
                                     {},0,0,vp,{0,0});
        }
        renderer.beginViewModel(projection);
        player.renderFirstPerson(renderer,projection,arm,std::nullopt,{sky,0});
        PostProcessState post;
        post.inverseViewProjection=glm::inverse(vp);
        post.cameraPosition=camera;
        renderer.finishScene(post);
        VulkanDiagnostics::requestCapture(renderer);
        renderer.endFrame();
        const auto pixels=VulkanDiagnostics::readCapture(renderer);
        const size_t i=(height/2*width+width/2)*4;
        return glm::vec3(pixels.at(i),pixels.at(i+1),pixels.at(i+2));
    };
    const auto lit=sample(0,1,false), dark=sample(0,0,false), high=sample(300,1,true);
    if (glm::length(lit)<50 || glm::length(lit-dark)<25 || glm::distance(lit,high)>4)
        throw std::runtime_error("player arm missing, unlit or occluded by world depth");
}

int main(int argc, char** argv) try {
    if (argc != 2 && argc != 3) return 2;
    try {
        if(argc==3) controlCapture=std::string(argv[2])+".control.ppm";
        Window window(width, height, "MinecraftC model altitude regression",
                      Window::SurfaceMode::Vulkan, false, false);
        VulkanRenderer renderer;
        renderer.initialize(window, std::filesystem::absolute(argv[1]));
        renderer.setVisualQuality(VisualQuality::Low);
        renderer.setEnhancedVisuals(false);
        for (const auto mode : {model::AlphaMode::Opaque, model::AlphaMode::Mask,
                                model::AlphaMode::Blend}) {
            const auto model = renderer.modelRenderer().upload(makeModel(mode));
            for (bool heaven : {false, true}) {
                RenderEnvironment environment;
                if (heaven) environment = OfficialHeaven::environment(environment);
                const auto reference = capture(renderer, model, environment, 0);
                if (reference.g < reference.r + 20 || reference.g < reference.b + 20)
                    throw std::runtime_error("reference model did not retain its green color");
                for (float altitude : {-64.0f, 64.0f, 125.0f, 160.0f, 256.0f, 319.0f}) {
                    // Also translate horizontally: no render-origin component
                    // may masquerade as camera-to-surface distance.
                    const auto actual = capture(renderer, model, environment, altitude, 240);
                    if (glm::any(glm::greaterThan(glm::abs(actual-reference), glm::vec3(2))))
                        throw std::runtime_error("model color changed with altitude/camera translation");
                }
                const float fogEnd = (Config::RENDER_DISTANCE + 0.5f) * Config::CHUNK_SIZE_X;
                const auto distant = capture(renderer, model, environment, 256, 240, fogEnd+20);
                if (glm::length(distant-reference) < 30)
                    throw std::runtime_error("actual distance no longer applies model fog");
            }
        }
        // Four asymmetric texels exercise the uploaded UV attribute and shader
        // sampling, so neither a constant UV nor a vertical flip can pass.
        for (int texel=0;texel<4;++texel) {
            auto asset=makeModel(model::AlphaMode::Opaque);
            asset->materials[0].baseColor=glm::vec4(1);
            asset->materials[0].image=0;
            model::ImageData image;image.width=2;image.height=2;
            image.pixels={255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255};
            asset->images.push_back(image);
            for(auto& vertex:asset->primitives[0].vertices)
                vertex.uv={.25f+.5f*(texel%2),.25f+.5f*(texel/2)};
            const auto color=capture(renderer,renderer.modelRenderer().upload(asset),RenderEnvironment{},0);
            if(texel<3) {
                for(int channel=0;channel<3;++channel)
                    if(channel==texel ? color[channel]<60 : color[channel]>color[texel]*.3f)
                        throw std::runtime_error("asymmetric texture UV sampled wrong texel");
            } else if(glm::any(glm::lessThan(color,glm::vec3(60))))
                throw std::runtime_error("white texture UV sampled wrong texel");
        }
        nativeMobReadback(renderer,std::filesystem::absolute(argv[1]),argc==3?argv[2]:nullptr);
        droppedLightReadback(renderer);
        playerReadback(renderer,std::filesystem::absolute(argv[1]));
        modelBatchCases(renderer,argc==3?argv[2]:nullptr);
        std::cout << "PASS Vulkan model fog: both dimensions, opaque/mask/blend, "
                     "Y=-64..319, camera translation, distant fog and asymmetric UV sampling\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
} catch (...) {
    return TestSupport::reportUnhandledException(__FILE__);
}
