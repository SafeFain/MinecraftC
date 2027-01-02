#pragma once

#include "world/RedstoneScheduler.h"
#include <vector>

// A dimension owns one ordered queue. Parking preserves remaining delay,
// identity and sequence even when a chunk leaves only the simulation window.
class BlockTimeline {
    struct ChunkDependencyTracker {
        using Key=std::pair<int,int>;
        using Target=std::pair<Redstone::Position,Redstone::EventKind>;
        std::map<Key,std::set<Target>> waiting;
        std::map<Target,Key> targets;
        void forget(Target target) {
            const auto it=targets.find(target);
            if(it==targets.end())return;
            auto group=waiting.find(it->second);
            group->second.erase(target);
            if(group->second.empty())waiting.erase(group);
            targets.erase(it);
        }
    } m_dependencies;

    using Key = ChunkDependencyTracker::Key;
    using Target = ChunkDependencyTracker::Target;

    void resume(Key key, uint64_t fluidTick) {
        auto parked = paused.extract(key);
        if (parked) queue.resumeChunk(parked.mapped(), fluidTick);
    }

    size_t wake(Key key, uint64_t fluidTick) {
        auto group=m_dependencies.waiting.extract(key);
        if(!group)return 0;
        const auto count = group.mapped().size();
        for(const auto& target:group.mapped()) {
            m_dependencies.targets.erase(target);
            const Redstone::EventKey lookup{target.first,0,target.second};
            const auto* index=queue.indexFor(lookup);
            if(!index || !index->count(lookup))continue;
            const auto e=index->at(lookup);
            if(e.due==UINT64_MAX)
                queue.scheduleAt(e.position,e.kind,(e.phase()==2?fluidTick:queue.tick())+1,e.payload,true,e.sequence,e.identity);
        }
        return count;
    }

    BlockUpdateScheduler queue;
    bool limited = false;
    std::set<Key> active;
    std::set<Key> changed;
    std::map<Key, std::vector<Redstone::Event>> paused;
public:
    BlockUpdateScheduler& events() { return queue; }
    const BlockUpdateScheduler& events() const { return queue; }
    const auto& window() const { return active; }
    bool isLimited() const { return limited; }
    void clearWindow() { active.clear(); }
    void discard(Key key) { paused.erase(key); }
    const std::vector<Redstone::Event>* parked(Key key) const {
        auto it = paused.find(key);
        return it == paused.end() ? nullptr : &it->second;
    }

    template<class Visit>
    bool retire(Key key, uint64_t fluidTick, Visit visit) {
        // updateWindow already marked parked timers dirty. Only newly paused
        // events change that snapshot, even if an autosave has since flushed it.
        auto events = queue.pauseChunk(key.first, key.second, fluidTick);
        if (events.empty()) return false;
        auto& bucket = paused[key];
        for (auto e : events) {
            visit(e);
            if (waitingFor({e.position, e.kind})) {
                forget({e.position, e.kind});
                e.due = 1;
            }
            bucket.push_back(e);
        }
        return true;
    }

    template<class Notify, class Leave>
    void select(std::set<Key> next, Notify notify, Leave leave) {
        for (auto key : next) if (!active.contains(key)) notify(key);
        for (auto key : active) {
            if (next.contains(key)) continue;
            notify(key);
            if (limited) {
                changed.insert(key);
                leave(key);
            }
        }
        active = std::move(next);
    }

    size_t boundaryWaitCount() const { return m_dependencies.targets.size(); }
    bool waitingFor(Target target) const { return m_dependencies.targets.contains(target); }
    void forget(Target target) { m_dependencies.forget(target); }

    void setLimited(bool enabled) {
        if (enabled && !limited)
            for (const auto& entry : queue.timerChunks) changed.insert(entry.first);
        limited = enabled;
    }

    void wait(Redstone::Position position, Redstone::EventKind kind, uint16_t payload,
              Key missing, const Redstone::Event* event) {
        const ChunkDependencyTracker::Target target{position,kind};
        m_dependencies.forget(target);
        m_dependencies.targets.emplace(target,missing);
        m_dependencies.waiting[missing].insert(target);
        // Keep the instance indexed for cancellation and persistence while asleep.
        queue.scheduleAt(target.first,kind,UINT64_MAX,payload,true,
                               event?event->sequence:0,event?event->identity:0);
    }

    void touch(Key key, uint64_t fluidTick) {
        // An edit can replace a parked instance before reactivation.
        resume(key, fluidTick);
        if (limited && !active.contains(key)) changed.insert(key);
    }

    template<class MarkDirty>
    size_t updateWindow(uint64_t fluidTick, MarkDirty markDirty) {
        if (limited) {
            for (const auto& key : changed) {
                if (active.contains(key)) continue;
                auto events = queue.pauseChunk(key.first, key.second, fluidTick);
                if (events.empty()) continue;
                auto& bucket = paused[key];
                for (auto& event : events) {
                    if (waitingFor({event.position, event.kind})) {
                        forget({event.position, event.kind});
                        event.due = 1;
                    }
                    bucket.push_back(event);
                }
                markDirty(key);
            }
        }
        changed.clear();
        size_t wakes = 0;
        for (const auto& key : active) {
            if (!paused.empty()) resume(key, fluidTick);
            if (!m_dependencies.waiting.empty()) wakes += wake(key, fluidTick);
        }
        return wakes;
    }
};
