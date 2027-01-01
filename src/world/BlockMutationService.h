#pragma once

#include "world/BlockUpdateSystem.h"
#include "world/BlockEdit.h"
#include <deque>

class WorldLighting;
class IBlockMutationHost : public virtual IBlockView {
public:
    virtual bool acceptsEdit() const = 0;
    virtual DimensionId dimension() const = 0;
    virtual const Plugins::ContentState& registry() const = 0;
    virtual bool pistonReserved(const glm::ivec3&) const = 0;
    virtual void setBlock(int,int,int,BlockId) = 0;
    virtual void finishBlockChange(const glm::ivec3&,BlockId,BlockId,bool,uint64_t) = 0;
    virtual void drainNeighbors() = 0;
    virtual bool circuitPublishing() const = 0;
    virtual bool fluidBatchActive() const = 0;
    virtual void invalidateTogether(int,int) = 0;
};

// Own the write barrier and the resumable list of effects. A callback may
// start another transaction after the raw writes have finished.
class BlockMutationService {
    struct Change { glm::ivec3 position; BlockId previous,current; bool record; uint64_t revision; };
    bool writing = false, inCommit = false, pairing = false;
    std::vector<Change> changes;
    uint64_t epoch = 0;
    using Observer = std::function<void(int,int,uint64_t,uint32_t,BlockId,bool)>;
    struct Notice {
        int cx, cz;
        uint64_t revision;
        uint32_t index;
        BlockId block;
        bool record;
    };
    Observer observer;
    std::deque<Notice> notices;
    bool notifying = false;
    IBlockMutationHost& m_host;
    BlockUpdateSystem& updates;
    WorldLighting& lighting;
    ChunkStore& chunks;
    IWorldDiagnostics::NaturalStats& stats;

public:
    using ChunkGroup = std::set<std::pair<int,int>>;
    using TransactionSink = std::function<void(ChunkGroup)>;
    BlockMutationService(IBlockMutationHost& host, BlockUpdateSystem& u, WorldLighting& l,
                         ChunkStore& c, IWorldDiagnostics::NaturalStats& counters)
        : m_host(host), updates(u), lighting(l), chunks(c), stats(counters) {}
    void reset() {
        ++epoch;
        changes.clear();
        notices.clear();
        writing = inCommit = pairing = false;
    }
    void setObserver(Observer next) {
        notices.clear();
        observer = std::move(next);
    }
    void recordWrite(int cx, int cz, uint64_t revision, uint32_t index, BlockId id, bool record) {
        if (observer) notices.push_back({cx,cz,revision,index,id,record});
    }
    void publishWrites();
    bool committing() const { return inCommit; }
    bool paired() const { return pairing; }
    bool collect(glm::ivec3 p, BlockId before, BlockId after, bool record, uint64_t revision) {
        if (!writing) return false;
        changes.push_back({p,before,after,record,revision});
        return true;
    }
    template<class Write> bool stage(Write write) {
        FlagScope transaction(writing), pairedGuard(pairing), commit(inCommit);
        return write();
    }
    void publishRevision(Chunk& chunk, glm::ivec3 position, bool fluid, uint64_t tick,
                         bool needsLighting);
    bool effects(size_t& cursor, size_t& work);
    void apply(const std::map<Redstone::Position,BlockId>& edits, BlockEditMode mode);
    void setSink(TransactionSink sink) { m_sink = std::move(sink); }
    class BlockEditBatch {
    public:
        explicit BlockEditBatch(BlockMutationService& owner,BlockEditMode kind)
            : service(owner), epoch(owner.epoch), mode(kind) {
            if(kind==BlockEditMode::Generation || kind==BlockEditMode::Restore)
                throw std::invalid_argument("Silent edits require a chunk installation");
        }
        void setBlock(glm::ivec3 p,BlockId block) { edits[Redstone::position(p)]=block; }
        bool commit();
    private:
        BlockMutationService& service;
        uint64_t epoch;
        BlockEditMode mode;
        std::map<Redstone::Position,BlockId> edits;
    };
private:
    TransactionSink m_sink;
};
