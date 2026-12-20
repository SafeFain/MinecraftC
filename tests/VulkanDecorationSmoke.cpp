#include "TestSupport.h"
#include "plugins/official_heaven/HeavenEnvironment.h"
#include "HeavenContentFixture.h"
#include "core/Window.h"
#include "renderer/backend/vulkan/VulkanRenderer.h"
#include "renderer/backend/vulkan/VulkanDiagnostics.h"
#include <fstream>
#include "world/ChunkMesh.h"
#include "world/ChunkMeshBuilder.h"
#include "world/WorldGenerator.h"

#include <glm/gtc/matrix_transform.hpp>

#include <filesystem>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) try {
    installHeavenFixture();
    if (argc < 2 || argc > 3) {
        std::cerr << "Usage: vulkan_decoration_smoke <asset-directory> [--natural|--natural-preview|--ecology|--ecology-preview|--heaven|--heaven-preview|--heaven-island|--attachments]\n";
        return 2;
    }
    const std::string mode = argc == 3 ? argv[2] : "";
    const bool attachments = mode == "--attachments";
    if (!mode.empty() && !attachments && mode != "--natural" && mode != "--natural-preview" &&
        mode != "--ecology" && mode != "--ecology-preview" &&
        mode != "--heaven" && mode != "--heaven-preview" && mode != "--heaven-island") return 2;
    const bool island = mode == "--heaven-island";
    const bool heaven = island || mode == "--heaven" || mode == "--heaven-preview";
    const bool ecology = mode == "--ecology" || mode == "--ecology-preview";
    const bool natural = !mode.empty();
    const int frames = (mode == "--natural-preview" || mode == "--ecology-preview" || mode == "--heaven-preview") ? 1200 : 120;
    const int count = attachments ? 4 : heaven ? 16 : ecology ? 28 : natural ? 24 : 18;
    const int first = heaven ? 253 : ecology ? 225 : natural ? 201 : 183;
    const int cubes = attachments ? count : heaven ? 10 : ecology ? 15 : natural ? 13 : 18;
    const int plants = attachments ? 0 : heaven ? 6 : ecology ? 13 : natural ? 11 : 0;
    try {
        Window window(960, 540, "MinecraftC natural materials smoke",
                      Window::SurfaceMode::Vulkan, false, false);
        VulkanRenderer renderer;
        renderer.initialize(window, std::filesystem::absolute(argv[1]));
        if (getAtlasTextureIndex(BlockTexture::BlackWool) != 161)
            throw std::runtime_error("Black wool lost its generated atlas slot");
        renderer.setVisualQuality(VisualQuality::Medium);
        renderer.setEnhancedVisuals(false);
        std::vector<uint16_t> blocks(Config::CHUNK_SIZE_X * Config::CHUNK_SIZE_Z *
                                    Config::CHUNK_SIZE_Y, 0);
        int maxima[Config::CHUNK_SIZE_X][Config::CHUNK_SIZE_Z]{};
        const BlockId fixture[]{BlockId::STONE_BRICKS,BlockId::TORCH,BlockId::WALL_TORCH_WEST,
                                Redstone::block({Redstone::Kind::Torch,Redstone::Face::East,15})};
        const auto material = [&](int i) {return attachments ? fixture[i] : BlockId(first+i);};
        for (int i = 0; i < count; ++i) {
            const int x = attachments ? (i==2 ? 6 : i==3 ? 8 : 7) : 2 + (i % 6) * 2;
            const int y = attachments ? (i==1 ? 71 : 70) : 66 + (3 - i / 6) * 2;
            const int z = 8;
            blocks[x + z * 16 + Config::worldYToStorageY(y) * 256] =
                static_cast<uint16_t>(material(i));
            maxima[x][z] = y;
        }
        ChunkMesh mesh;
        mesh.build(0, 0, blocks.data(), maxima,
            [](int, int, int) { return BlockId::AIR; },
            [](int, int, int) { return LightSample{15, 0}; });
        const size_t faces = cubes*6 + (attachments ? 4 : 0); // separate redstone cap
        const size_t opaque = faces*6 + plants*24;
        if (mesh.vertices.size() != faces*4+plants*8 ||
            mesh.indices.size() != opaque*2 ||
            mesh.opaqueIndexCount != opaque || mesh.translucentIndexCount != 0 ||
            mesh.shadowCasterIndexOffset != mesh.opaqueIndexCount ||
            mesh.shadowCasterIndexCount != opaque || mesh.indexCount != mesh.indices.size())
            throw std::runtime_error("Decoration cube geometry/layer handoff mismatch");
        for (int i = 0; i < count; ++i) {
            const float tile = getFaceTextureIndex(material(i), FaceDir::TOP);
            bool found = false;
            for (const auto& vertex : mesh.vertices) if (std::floor(vertex.tile) == tile) found = true;
            if (!found) throw std::runtime_error("Decoration material missing from CPU mesh");
        }
        renderer.uploadChunkMesh(mesh);
        glm::vec3 camera(7.5f, 70.0f, 0.0f);
        glm::vec3 lookAt(7.5f, 69.5f, 8.5f);
        if (attachments) {
            camera={7.5f,71.1f,6.35f};
            lookAt={7.5f,70.8f,8.5f};
        }
        if (island) {
            renderer.releaseChunkMesh(mesh);
            WorldGenerator generator(1234567890ULL,WorldType::Normal,DimensionId::Heaven);
            const auto spawn=generator.heavenSpawnBlock();
            const int cx=static_cast<int>(std::floor(spawn.x/16.0));
            const int cz=static_cast<int>(std::floor(spawn.z/16.0));
            Chunk chunk(cx,cz);
            generator.generate(chunk);
            chunk.copyColumnMaxY(maxima);
            mesh.build(0,0,chunk.rawBlocks(),maxima,
                [](int,int,int){return BlockId::AIR;},
                [](int,int,int){return LightSample{15,0};});
            if (mesh.opaqueIndexCount==0 || mesh.indexCount!=mesh.indices.size())
                throw std::runtime_error("Generated Heaven island lost geometry metadata");
            renderer.uploadChunkMesh(mesh);
            camera=glm::vec3(8,spawn.y+14,-28);
            lookAt=glm::vec3(8,spawn.y,8);
        }
        const auto view = glm::lookAt(camera, lookAt, glm::vec3(0,1,0));
        const auto vp = glm::perspective(glm::radians(70.0f), window.aspectRatio(),
                                         0.1f, 128.0f) * view;
        const RenderEnvironment environment = heaven ? OfficialHeaven::environment(DayNightCycle{}.evaluate()) :
            DayNightCycle{}.evaluate();
        for (int frame = 0; frame < frames; ++frame) {
            renderer.beginFrame();
            renderer.setEnvironment(environment, camera);
            renderer.setViewProjection(vp);
            renderer.renderSky(environment, glm::inverse(vp), camera, false);
            renderer.renderChunk(mesh, glm::mat4(1), vp);
            PostProcessState post;
            post.environment = environment;
            post.cameraPosition = camera;
            post.inverseViewProjection = glm::inverse(vp);
            renderer.finishScene(post);
            if (attachments && frame==frames-1) VulkanDiagnostics::requestCapture(renderer);
            renderer.endFrame();
        }
        renderer.waitIdle();
        if (attachments) {
            const auto pixels=VulkanDiagnostics::readCapture(renderer);
            if (pixels.size()!=size_t(window.width())*window.height()*4)
                throw std::runtime_error("Attachment capture unavailable");
            std::ofstream out(std::filesystem::temp_directory_path()/"minecraftc-attachments.ppm",std::ios::binary);
            out<<"P6\n"<<window.width()<<' '<<window.height()<<"\n255\n";
            for (size_t i=0;i<pixels.size();i+=4) out.write(reinterpret_cast<const char*>(pixels.data()+i),3);
            if (!out) throw std::runtime_error("Attachment capture write failed");
        }
        renderer.releaseChunkMesh(mesh);
        std::cout << "Decoration smoke: " << count << " materials, " << frames << " Vulkan frames, geometry/layer/upload handoff passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Decoration smoke failed: " << error.what() << '\n';
        return 1;
    }
} catch (...) {
    return TestSupport::reportUnhandledException(__FILE__);
}
