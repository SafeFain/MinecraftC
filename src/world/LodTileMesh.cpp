#include "world/LodInternal.h"
#include "world/WorldGenerator.h"
#include "plugins/ContentQueries.h"
#include "Config.h"

#include "world/ChunkMeshBuilder.h"
#include "world/Chunk.h"

using LodDetail::isFullyExact;

namespace {
bool isLodTreeFoliage(BlockId block) {
    return block == BlockId::LEAVES || block == BlockId::BIRCH_LEAVES ||
           block == BlockId::SPRUCE_LEAVES || block == BlockId::JUNGLE_LEAVES ||
           block == BlockId::ACACIA_LEAVES || block == BlockId::SKYROOT_LEAVES ||
           block == BlockId::CACTUS_BLOCK;
}

bool isFineLodDecoration(BlockId block, const Plugins::ContentState& registry) {
    if(const auto* custom=Plugins::pluginBlock(block, registry))
        return custom->properties.shape==RenderShape::Cross||custom->properties.shape==RenderShape::CeilingCross;
    return block == BlockId::STARFLOWER || block == BlockId::CLOUD_BLOOM ||
           block == BlockId::GLOWSHROOM ||
           (block >= BlockId::SKY_FERN && block <= BlockId::HANGING_CLOUD_VINE);
}

bool lodSideOccluded(BlockId source, BlockId cover, const Plugins::ContentState& registry) {
    if (isFluid(source)) {
        return (isWater(source) && isWater(cover)) ||
            (isLava(source) && isLava(cover)) || isSolid(cover, registry);
    }
    return !shouldRenderCubeFace(source, cover, registry);
}

void appendVisibleIntervals(const LodSpan& source, const LodColumn* neighbor,
                            std::vector<std::pair<int, int>>& result, const Plugins::ContentState& registry) {
    result.clear();
    result.push_back({source.bottom, source.top});
    if (!neighbor) return;
    for (const LodSpan& cover : neighbor->spans) {
        // Water is translucent: it cannot hide the opaque bank behind it.
        // Match the exact chunk mesher's cube/fluid face rules instead of
        // treating every neighboring span as an opaque occluder.
        if (!lodSideOccluded(source.block, cover.block, registry)) continue;
        std::vector<std::pair<int, int>> next;
        for (const auto& interval : result) {
            if (cover.top < interval.first || cover.bottom > interval.second) {
                next.push_back(interval);
                continue;
            }
            if (cover.bottom > interval.first)
                next.push_back({interval.first, cover.bottom - 1});
            if (cover.top < interval.second)
                next.push_back({cover.top + 1, interval.second});
        }
        result.swap(next);
        if (result.empty()) break;
    }
}

void emitFace(const Plugins::ContentState& registry, ChunkMesh& mesh, std::vector<unsigned int>& opaque,
              std::vector<unsigned int>& translucent, FaceDir face,
              const glm::vec3& minimum, const glm::vec3& maximum,
              BlockId block, float faceOffset = 0.0f) {
    const BlockProperties& properties = getBlockProps(block, registry);
    const float tile = static_cast<float>(getFaceTextureIndex(block, face, registry)) + 15.0f / 512.0f;
    std::vector<unsigned int>& indices = properties.layer == RenderLayer::Translucent
        ? translucent : opaque;
    const unsigned int base = static_cast<unsigned int>(mesh.vertices.size());
    std::array<int, 8> vertexForCorner;
    vertexForCorner.fill(-1);
    for (int cornerIndex : FACE_INDICES[static_cast<size_t>(face)]) {
        int& localIndex = vertexForCorner[static_cast<size_t>(cornerIndex)];
        if (localIndex < 0) {
            const glm::vec3 corner = CUBE_CORNERS[static_cast<size_t>(cornerIndex)];
            const glm::vec3 position = minimum + corner * (maximum - minimum);
            const float u = (face <= FaceDir::BOTTOM || face >= FaceDir::RIGHT)
                ? corner.z * (maximum.z - minimum.z)
                : corner.x * (maximum.x - minimum.x);
            const float v = face <= FaceDir::BOTTOM
                ? corner.x * (maximum.x - minimum.x)
                : corner.y * (maximum.y - minimum.y);
            localIndex = static_cast<int>(mesh.vertices.size() - base);
            mesh.vertices.push_back({position.x, position.y, position.z,
                1.0f, 1.0f, 0.0f, properties.alpha, u, v, tile,
                blockFaceRenderData(block, face, registry) + faceOffset});
        }
        indices.push_back(base + static_cast<unsigned int>(localIndex));
    }
}
}

namespace {
BlockId exactColumnBlock(const LodColumn& column, int y) {
    for (const LodSpan& span : column.spans) {
        if (y < span.bottom) break;
        if (y <= span.top) return span.block;
    }
    return BlockId::AIR;
}

ChunkMesh buildExactLodTileMesh(const LodTileData& data,
                                const LodExactNeighborTiles* neighbors,
                                bool sealTileEdges, const Plugins::ContentState& registry) {
    std::vector<uint16_t> blocks(static_cast<size_t>(Config::CHUNK_VOLUME), 0);
    int columnMaxY[Config::CHUNK_SIZE_X][Config::CHUNK_SIZE_Z];
    for (auto& column : columnMaxY)
        std::fill(std::begin(column), std::end(column), Config::WORLD_MIN_Y - 1);
    auto index = [](int x, int y, int z) {
        return x + z * Config::CHUNK_SIZE_X +
            Config::worldYToStorageY(y) * Config::CHUNK_SIZE_X * Config::CHUNK_SIZE_Z;
    };
    for (int z = 0; z < Config::CHUNK_SIZE_Z; ++z) {
        for (int x = 0; x < Config::CHUNK_SIZE_X; ++x) {
            for (const LodSpan& span : data.at(x, z).spans) {
                const int bottom = std::max<int>(span.bottom, Config::WORLD_MIN_Y);
                const int top = std::min<int>(span.top, Config::WORLD_MAX_Y - 1);
                for (int y = bottom; y <= top; ++y)
                    blocks[static_cast<size_t>(index(x, y, z))] =
                        static_cast<uint16_t>(span.block);
                columnMaxY[x][z] = std::max(columnMaxY[x][z], top);
            }
        }
    }

    auto neighborBlock = [&](int x, int y, int z) -> BlockId {
        if (!Config::isValidWorldY(y)) return BlockId::AIR;
        if (x >= 0 && x < Config::CHUNK_SIZE_X &&
            z >= 0 && z < Config::CHUNK_SIZE_Z)
            return static_cast<BlockId>(blocks[static_cast<size_t>(index(x, y, z))]);

        const int dx = x < 0 ? -1 : (x >= Config::CHUNK_SIZE_X ? 1 : 0);
        const int dz = z < 0 ? -1 : (z >= Config::CHUNK_SIZE_Z ? 1 : 0);
        const int localX = x < 0 ? Config::CHUNK_SIZE_X - 1 :
            (x >= Config::CHUNK_SIZE_X ? 0 : x);
        const int localZ = z < 0 ? Config::CHUNK_SIZE_Z - 1 :
            (z >= Config::CHUNK_SIZE_Z ? 0 : z);
        if (neighbors) {
            for (size_t i = 0; i < ChunkMesh::NEIGHBOR_DEPENDENCY_OFFSETS.size(); ++i) {
                const auto& offset = ChunkMesh::NEIGHBOR_DEPENDENCY_OFFSETS[i];
                if (offset[0] == dx && offset[1] == dz && (*neighbors)[i])
                    return exactColumnBlock((*neighbors)[i]->at(localX, localZ), y);
            }
        }

        // Match the prior LOD edge policy when an adjacent exact cache does
        // not exist: extend fluid at the boundary so a missing tile cannot
        // create a full-depth ocean wall, while ordinary solids expose a face.
        const int edgeX = std::clamp(x, 0, Config::CHUNK_SIZE_X - 1);
        const int edgeZ = std::clamp(z, 0, Config::CHUNK_SIZE_Z - 1);
        const BlockId edge = static_cast<BlockId>(
            blocks[static_cast<size_t>(index(edgeX, y, edgeZ))]);
        return isFluid(edge) ? edge : BlockId::AIR;
    };
    auto fixedLodLight = [](int, int, int) -> LightSample { return {15, 0}; };

    ChunkMesh mesh;
    mesh.build(0, 0, blocks.data(), columnMaxY, neighborBlock, fixedLodLight, nullptr, registry);
    // LOD is never submitted to the shadow pass.  The shared builder reuses
    // opaque vertices for shadow indices, so trimming the unused tail retains
    // every visible index without changing geometry.
    const size_t visibleIndices = mesh.translucentIndexOffset +
        mesh.translucentIndexCount;
    mesh.indices.resize(visibleIndices);
    if (sealTileEdges) {
        std::vector<unsigned int> opaque(
            mesh.indices.begin(), mesh.indices.begin() +
                static_cast<std::ptrdiff_t>(mesh.opaqueIndexCount));
        std::vector<unsigned int> translucent(
            mesh.indices.begin() +
                static_cast<std::ptrdiff_t>(mesh.translucentIndexOffset),
            mesh.indices.end());
        constexpr FaceDir faces[] = {FaceDir::FRONT, FaceDir::BACK,
                                     FaceDir::RIGHT, FaceDir::LEFT};
        for (int side = 0; side < 4; ++side) {
            for (int i = 0; i < Config::CHUNK_SIZE_X; ++i) {
                const int x = side == 2 ? Config::CHUNK_SIZE_X - 1 :
                    side == 3 ? 0 : i;
                const int z = side == 0 ? 0 :
                    side == 1 ? Config::CHUNK_SIZE_Z - 1 : i;
                const int neighborX = side == 2 ? Config::CHUNK_SIZE_X :
                    side == 3 ? -1 : i;
                const int neighborZ = side == 0 ? -1 :
                    side == 1 ? Config::CHUNK_SIZE_Z : i;
                auto hiddenBlock = [&](int y) {
                    if (!Config::isValidWorldY(y)) return BlockId::AIR;
                    const BlockId block = static_cast<BlockId>(
                        blocks[static_cast<size_t>(index(x, y, z))]);
                    if (getBlockProps(block, registry).shape != RenderShape::Cube &&
                        !isFluid(block))
                        return BlockId::AIR;
                    const BlockId cover = neighborBlock(neighborX, y, neighborZ);
                    return lodSideOccluded(block, cover, registry)
                        ? block : BlockId::AIR;
                };
                for (int y = Config::WORLD_MIN_Y; y < Config::WORLD_MAX_Y;) {
                    const BlockId block = hiddenBlock(y);
                    if (block == BlockId::AIR) { ++y; continue; }
                    const int bottom = y;
                    while (y + 1 < Config::WORLD_MAX_Y &&
                           hiddenBlock(y + 1) == block) ++y;
                    const float top = isFluid(block)
                        ? static_cast<float>(y) + fluidSurfaceHeight(block) - 0.001f
                        : static_cast<float>(y + 1);
                    glm::vec3 minimum(static_cast<float>(x),
                        static_cast<float>(bottom), static_cast<float>(z));
                    glm::vec3 maximum(minimum.x + 1.0f, top, minimum.z + 1.0f);
                    if (side == 0) maximum.z = minimum.z;
                    else if (side == 1) minimum.z = maximum.z;
                    else if (side == 2) minimum.x = maximum.x;
                    else maximum.x = minimum.x;
                    emitFace(registry, mesh, opaque, translucent, faces[side],
                        minimum, maximum, block, 64.0f);
                    ++y;
                }
            }
        }
        mesh.indices = std::move(opaque);
        mesh.opaqueIndexCount = mesh.indices.size();
        mesh.translucentIndexOffset = mesh.indices.size();
        mesh.indices.insert(mesh.indices.end(), translucent.begin(),
                            translucent.end());
        mesh.translucentIndexCount = translucent.size();
    }
    mesh.shadowCasterIndexOffset = 0;
    mesh.shadowCasterIndexCount = 0;
    mesh.indexCount = mesh.indices.size();
    return mesh;
}
}

ChunkMesh buildLodTileMesh(const LodTileData& data, int cellSize,
                           int maximumSpans,
                           const LodExactNeighborTiles* neighbors,
                           const LodNeighborEdges* edges,
                           bool sealTileEdges,bool skyLight,
                           const Plugins::ContentState& registry) {
    if (cellSize == 1 && isFullyExact(data)) {
        auto mesh=buildExactLodTileMesh(data, neighbors, sealTileEdges, registry);
        if(!skyLight)for(auto& vertex:mesh.vertices)vertex.skyLight=0;
        return mesh;
    }

    ChunkMesh mesh;
    std::vector<unsigned int> opaque, translucent;
    std::vector<std::pair<int, int>> intervals;
    for (int z = 0; z < LodTileData::SIDE; ++z) {
        for (int x = 0; x < LodTileData::SIDE; ++x) {
            const LodColumn& column = data.at(x, z);
            // The precision budget may simplify decoration, but dropping a
            // lower solid span removes an entire floating Heaven island.
            const size_t first = column.spans.size() > static_cast<size_t>(maximumSpans)
                ? column.spans.size() - static_cast<size_t>(maximumSpans) : 0;
            for (size_t spanIndex = 0; spanIndex < column.spans.size(); ++spanIndex) {
                const LodSpan& span = column.spans[spanIndex];
                const BlockProperties& properties = getBlockProps(span.block, registry);
                if (spanIndex < first && !properties.solid &&
                    !isFluid(span.block)) continue;
                if (cellSize > 1 && !properties.solid && !isFluid(span.block) &&
                    !(cellSize <= 2 && isFineLodDecoration(span.block, registry)))
                    continue;
                const float x0 = static_cast<float>(x * cellSize);
                const float x1 = static_cast<float>((x + 1) * cellSize);
                const float z0 = static_cast<float>(z * cellSize);
                const float z1 = static_cast<float>((z + 1) * cellSize);
                // Match the shared fluid mesher's source height. LOD used to
                // cap water at a full block while exact chunks cap a source at
                // 8/9, leaving a raised shelf wherever the two paths meet.
                const float spanTop = isFluid(span.block)
                    ? static_cast<float>(span.top) +
                        fluidSurfaceHeight(span.block) - 0.001f
                    : static_cast<float>(span.top + 1);
                emitFace(registry, mesh, opaque, translucent, FaceDir::TOP,
                    {x0, spanTop, z0}, {x1, spanTop, z1}, span.block);
                // A single approximate ground span has no visible underside.
                // Exact columns and floating multi-span terrain still retain
                // bottoms for caves, overhangs, and Heaven islands. Fluids
                // never have a bottom face in the exact mesher: emitting one
                // here makes it coplanar with the seabed top and causes the
                // sand/water pattern to flicker as the camera moves.
                const bool hasTreeOverlay = !column.exact &&
                    !column.spans.empty() &&
                    isLodTreeFoliage(column.spans.back().block);
                const bool coveredBelow = spanIndex > 0 &&
                    column.spans[spanIndex - 1].top + 1 >= span.bottom &&
                    getBlockProps(column.spans[spanIndex - 1].block, registry).solid;
                if (!isFluid(span.block) && (column.exact ||
                    (column.spans.size() > 1 &&
                     (!hasTreeOverlay || spanIndex + 1 == column.spans.size()))) &&
                    !coveredBelow) {
                    emitFace(registry, mesh, opaque, translucent, FaceDir::BOTTOM,
                        {x0, static_cast<float>(span.bottom), z0},
                        {x1, static_cast<float>(span.bottom), z1}, span.block);
                }
                struct Side { int dx, dz; FaceDir face; };
                constexpr Side sides[] = {{0,-1,FaceDir::FRONT}, {0,1,FaceDir::BACK},
                    {1,0,FaceDir::RIGHT}, {-1,0,FaceDir::LEFT}};
                for (size_t sideIndex = 0; sideIndex < std::size(sides); ++sideIndex) {
                    const Side& side = sides[sideIndex];
                    const int nx = x + side.dx, nz = z + side.dz;
                    const LodColumn* neighbor = nx >= 0 && nx < LodTileData::SIDE &&
                        nz >= 0 && nz < LodTileData::SIDE ? &data.at(nx, nz) : nullptr;
                    if (!neighbor && edges)
                        neighbor = &(*edges)[sideIndex][static_cast<size_t>(
                            side.dx == 0 ? x : z)];
                    // Direct mesh callers may omit edge samples. In that case
                    // an unknown fluid neighbor must not create a full-depth
                    // square wall across an otherwise continuous ocean.
                    const bool tileEdge = nx < 0 || nx >= LodTileData::SIDE ||
                        nz < 0 || nz >= LodTileData::SIDE;
                    if (!neighbor && isFluid(span.block)) intervals.clear();
                    else appendVisibleIntervals(span, neighbor, intervals, registry);
                    auto emitInterval = [&](const std::pair<int, int>& interval,
                                            float faceOffset) {
                        glm::vec3 minimum{x0, static_cast<float>(interval.first), z0};
                        glm::vec3 maximum{x1, static_cast<float>(interval.second + 1), z1};
                        if (isFluid(span.block) && interval.second == span.top)
                            maximum.y = spanTop;
                        if (side.face == FaceDir::FRONT) maximum.z = minimum.z;
                        else if (side.face == FaceDir::BACK) minimum.z = maximum.z;
                        else if (side.face == FaceDir::RIGHT) minimum.x = maximum.x;
                        else maximum.x = minimum.x;
                        emitFace(registry, mesh, opaque, translucent, side.face,
                                 minimum, maximum, span.block, faceOffset);
                    };
                    for (const auto& interval : intervals)
                        emitInterval(interval, 0.0f);
                    if (sealTileEdges && tileEdge) {
                        // Keep the portions hidden by a same-level neighbor as
                        // transition skirts. The fragment shader displays them
                        // only where the next tile belongs to another ring.
                        int next = span.bottom;
                        for (const auto& interval : intervals) {
                            if (next < interval.first)
                                emitInterval({next, interval.first - 1}, 64.0f);
                            next = interval.second + 1;
                        }
                        if (next <= span.top)
                            emitInterval({next, span.top}, 64.0f);
                    }
                }
            }
        }
    }
    mesh.indices = std::move(opaque);
    mesh.opaqueIndexCount = mesh.indices.size();
    mesh.translucentIndexOffset = mesh.indices.size();
    mesh.indices.insert(mesh.indices.end(), translucent.begin(), translucent.end());
    mesh.translucentIndexCount = translucent.size();
    mesh.indexCount = mesh.indices.size();
    if(!skyLight)for(auto& vertex:mesh.vertices)vertex.skyLight=0;
    return mesh;
}
