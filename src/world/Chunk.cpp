#include "world/Chunk.h"
#include "world/RedstoneBlocks.h"
#include "world/BiomeBlockLogic.h"
#include <algorithm>
#include <stdexcept>
#include <bitset>

Chunk::Chunk(int cx, int cz, ContentContext content)
    : m_content(std::move(content)), cx(cx), cz(cz) {
    // blocks already zero-initialized (AIR)
    for (auto& column : m_columnMaxY)
        std::fill(std::begin(column), std::end(column), Config::WORLD_MIN_Y - 1);
}

void Chunk::publishGeneratedBlocks(const Chunk& source) {
    std::unique_lock lock(m_dataMutex);
    m_blocks=source.m_blocks;
    m_countsReady=false;
    ++m_blockRevision;++m_dataRevision;m_dirty=true;
    for(int x=0;x<Config::CHUNK_SIZE_X;++x)
        for(int z=0;z<Config::CHUNK_SIZE_Z;++z)recalcColumnMax(x,z);
}

void Chunk::loadRawBlocks(const std::vector<uint16_t>& blocks) {
    if (blocks.size() != m_blocks.size())
        throw std::runtime_error("Generated chunk cache has the wrong size");
    std::bitset<65536> checked;
    for (const uint16_t block : blocks) {
        if(checked.test(block))continue;
        if (!isValidBlockId(static_cast<BlockId>(block), content()))
            throw std::runtime_error("Generated chunk has an invalid block ID");
        checked.set(block);
    }
    std::unique_lock lock(m_dataMutex);
    std::copy(blocks.begin(), blocks.end(), m_blocks.begin());
    m_countsReady=false;
    ++m_blockRevision;
    ++m_dataRevision;
    for (int x = 0; x < Config::CHUNK_SIZE_X; ++x)
        for (int z = 0; z < Config::CHUNK_SIZE_Z; ++z)
            recalcColumnMax(x, z);
    m_dirty = true;
}

void Chunk::replaceRawLight(const std::vector<uint8_t>& light) {
    if (light.size() != m_light.size())
        throw std::runtime_error("Chunk light replacement has the wrong size");
    std::unique_lock lock(m_dataMutex);
    std::copy(light.begin(), light.end(), m_light.begin());
    ++m_dataRevision;
}

BlockId Chunk::getBlock(int x, int y, int z) const {
    if (x < 0 || x >= Config::CHUNK_SIZE_X ||
        !Config::isValidWorldY(y) ||
        z < 0 || z >= Config::CHUNK_SIZE_Z) {
        return BlockId::AIR;
    }
    std::shared_lock lock(m_dataMutex);
    return static_cast<BlockId>(m_blocks[index(x, y, z)]);
}

// Both the incremental section index and draw dispatch use the same
// classification. Mature crops no longer keep a section active by themselves.
BlockBehaviorRegistry::Random BlockBehaviorRegistry::randomBehavior(BlockId id, const Plugins::ContentState& registry) {
    if(id==BlockId::AIR)return Random::None;
    if(isLeafBlock(id, registry))return Random::Leaf;
    if(isFarmland(id))return Random::Farmland;
    if(isSapling(id))return Random::Sapling;
    if(Redstone::litOre(id))return Random::LitOre;
    if(isLava(id))return Random::Lava;
    if(isNetherWart(id) && id!=BlockId::NETHER_WART)return Random::Wart;
    if(id>=BlockId::WHEAT_0 && id<BlockId::WHEAT_7)return Random::Wheat;
    return Random::None;
}

namespace {
bool randomTickable(BlockId id, const Plugins::ContentState& registry) {
    return BlockBehaviorRegistry::randomBehavior(id, registry)!=BlockBehaviorRegistry::Random::None;
}
}

bool Chunk::needsSectionCounts() const {
    std::shared_lock lock(m_dataMutex);
    return !m_countsReady;
}

uint64_t Chunk::copySection(size_t section,SectionBlocks& out) const {
    std::shared_lock lock(m_dataMutex);
    if(section>=m_randomCounts.size())throw std::out_of_range("Invalid chunk section");
    std::copy_n(m_blocks.begin()+section*out.size(),out.size(),out.begin());
    return blockRevision();
}

Chunk::CountResult Chunk::readSectionCounts() const {
    std::shared_lock lock(m_dataMutex);
    CountResult result{blockRevision(),{}};
    for(size_t i=0;i<m_blocks.size();++i)
        if(randomTickable(static_cast<BlockId>(m_blocks[i]), content()))++result.counts[i/4096];
    return result;
}

void Chunk::publishSectionCounts(const CountResult& result) const {
    std::unique_lock lock(m_dataMutex);
    if(result.revision!=blockRevision() || m_countsReady)return;
    m_randomCounts=result.counts;
    m_countsReady=true;
}

Chunk::SectionCounts Chunk::randomTickCounts() const {
    for(;;) {
        {
            std::shared_lock lock(m_dataMutex);
            if(m_countsReady)return m_randomCounts;
        }
        publishSectionCounts(readSectionCounts());
    }
}

void Chunk::setBlock(int x, int y, int z, BlockId id) {
    if (x < 0 || x >= Config::CHUNK_SIZE_X ||
        !Config::isValidWorldY(y) ||
        z < 0 || z >= Config::CHUNK_SIZE_Z) {
        return;
    }

    std::unique_lock lock(m_dataMutex);
    writeBlockUnlocked(x,y,z,id);
}

bool Chunk::installBlockBatch(BlockEditMode mode,std::span<const BlockEdit> writes) {
    if(mode!=BlockEditMode::Generation && mode!=BlockEditMode::Restore)
        throw std::invalid_argument("Live block edits require a world transaction");
    for(const auto& [p,id]:writes)
        if(p.x<0 || p.x>=Config::CHUNK_SIZE_X || p.z<0 || p.z>=Config::CHUNK_SIZE_Z ||
           !Config::isValidWorldY(p.y) || !isValidBlockId(id, content()))
            throw std::invalid_argument("Invalid chunk batch");
    std::unique_lock lock(m_dataMutex);
    bool changed=false;
    for(const auto& [p,id]:writes) {
        const bool base=mode==BlockEditMode::Generation && hasBaseSnapshot();
        if(base && m_baseBlocks[index(p.x,p.y,p.z)]!=static_cast<uint16_t>(id)) {
            setBaseBlock(p.x,p.y,p.z,id);
            baseCacheDirty=true;
            changed=true;
        }
        if(m_blocks[index(p.x,p.y,p.z)]==static_cast<uint16_t>(id))continue;
        writeBlockUnlocked(p.x,p.y,p.z,id);
        changed=true;
    }
    return changed;
}

void Chunk::writeBlockUnlocked(int x,int y,int z,BlockId id) {
    const auto cell=index(x,y,z);
    if (m_blocks[cell] != static_cast<uint16_t>(id)) {
        ++m_blockRevision;
        if (m_countsReady) {
            if (randomTickable(static_cast<BlockId>(m_blocks[cell]), content())) --m_randomCounts[cell/4096];
            if (randomTickable(id, content())) ++m_randomCounts[cell/4096];
        }
    }
    m_blocks[index(x, y, z)] = static_cast<uint16_t>(id);
    ++m_dataRevision;
    m_dirty = true;

    // Update column max height
    if (id == BlockId::AIR) {
        if (y >= m_columnMaxY[x][z]) {
            recalcColumnMax(x, z);
        }
    } else {
        if (y > m_columnMaxY[x][z]) {
            m_columnMaxY[x][z] = y;
        }
    }
}

void Chunk::recalcColumnMax(int x, int z) {
    for (int y = Config::WORLD_MAX_Y - 1; y >= Config::WORLD_MIN_Y; --y) {
        if (m_blocks[index(x, y, z)] != 0) {
            m_columnMaxY[x][z] = y;
            return;
        }
    }
    m_columnMaxY[x][z] = Config::WORLD_MIN_Y - 1;
}
