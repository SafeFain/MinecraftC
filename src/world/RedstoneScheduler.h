#pragma once

#include "world/RedstoneRules.h"
#include <map>
#include <set>
#include <limits>
#include <deque>
#include <optional>
#include "Config.h"

namespace Redstone {
enum class EventKind : uint8_t { Output, ObserverOff, LampOff, Retry, Gravity, Button, Restore, Leaf, Support, Water, Lava };
struct Event {
    uint64_t due = 0;
    Position position;
    uint64_t identity = 0;
    EventKind kind = EventKind::Output;
    uint8_t value = 0;
    uint64_t sequence = 0;
    uint16_t payload = 0;
    int phase() const { return kind<=EventKind::Retry ? 0 : kind>=EventKind::Water ? 2 : 1; }
};
struct EventOrder {
    bool operator()(const Event& a, const Event& b) const {
        if(a.phase()!=b.phase())return a.phase()<b.phase();
        if(a.phase()==2)return std::tie(a.due,a.sequence,a.position,a.kind)<std::tie(b.due,b.sequence,b.position,b.kind);
        return std::tie(a.due,a.kind,a.position,a.sequence)<std::tie(b.due,b.kind,b.position,b.sequence);
    }
};
struct EventKey {
    Position position;
    uint64_t identity;
    EventKind kind;
    friend bool operator<(const EventKey& a,const EventKey& b) {
        return std::tie(a.position,a.identity,a.kind)<std::tie(b.position,b.identity,b.kind);
    }
};

} // namespace Redstone

// A scheduled event owns its component incarnation, not merely its coordinate.
// Removing and replacing a component cannot revive the removed component's pulse.
class BlockUpdateScheduler {
public:
    using Position = Redstone::Position;
    using Event = Redstone::Event;
    using EventKey = Redstone::EventKey;
    using EventKind = Redstone::EventKind;
    using EventOrder = Redstone::EventOrder;
    struct Stats { uint64_t executed=0, duplicates=0, canceled=0, deferred=0, elapsedNs=0; } stats;
    struct Snapshot {
        uint64_t tick,sequence;
        bool inTick;
        std::vector<Event> events;
    };
    Snapshot snapshot() const {
        return {m_tick,m_sequence,m_inTick,{m_events.begin(),m_events.end()}};
    }
    void restore(const Snapshot& state) {
        BlockUpdateScheduler restored;
        restored.m_tick=state.tick;
        restored.m_sequence=state.sequence;
        restored.m_inTick=state.inTick;
        for (const auto& e:state.events) {
            const EventKey key=e.phase()==0?EventKey{e.position,e.identity,e.kind}:timerKey(e);
            auto& index=e.phase()==0?restored.m_keys:restored.timerChunks[chunk(e.position)];
            if (!e.sequence || e.sequence>state.sequence || !e.identity || e.kind>EventKind::Lava ||
                (e.phase()==0 && e.value>15) || !index.emplace(key,e).second ||
                !restored.m_events.insert(e).second)
                throw std::invalid_argument("Invalid scheduler snapshot");
            if (e.phase()==2) ++restored.fluids;
        }
        *this=std::move(restored);
    }
    struct TraceEntry { uint64_t tick; Event event; };
    struct Trace {
        bool enabled=false;
        std::optional<Position> position;
        std::optional<std::pair<int,int>> region;
        std::deque<TraceEntry> history;
    } trace;
    void recordExecution(const Event& e) {
        ++stats.executed;
        if (!trace.enabled || (trace.position && *trace.position!=e.position) ||
            (trace.region && *trace.region!=chunk(e.position))) return;
        if (trace.history.size()>=Config::SIMULATION_TRACE_LIMIT) trace.history.pop_front();
        trace.history.push_back({m_tick,e});
    }
    size_t fluids=0;
    // The chunk index is also the position index for ordinary and fluid
    // events. Circuit transitions use their separate incarnation key.
    using TimerIndex=std::map<EventKey,Event>;
    std::map<std::pair<int,int>,TimerIndex> timerChunks;
    const TimerIndex* indexFor(const EventKey& key) const {
        if (key.kind<EventKind::Gravity) return &m_keys;
        const auto found=timerChunks.find(chunk(key.position));
        return found==timerChunks.end()?nullptr:&found->second;
    }
    static std::pair<int,int> chunk(Position p) {
        auto floor16=[](int x){return x/16-int(x%16<0);};
        return {floor16(p.x),floor16(p.z)};
    }
    bool hasScheduledTick(EventKey key) const {
        const uint64_t expected=key.identity;
        if (key.kind>=EventKind::Gravity) key.identity=0;
        const auto* index=indexFor(key);
        if (!index) return false;
        const auto found=index->find(key);
        return found!=index->end() && (!expected || expected==found->second.identity);
    }
    // The ordinary position index contains one current incarnation. Its
    // generation is carried by the event; the zero key groups all its kinds.
    static EventKey timerKey(const Event& e) {return {e.position,0,e.kind};}
    void eraseEvent(const Event& e) {
        auto bucket=timerChunks.find(chunk(e.position));
        if (bucket==timerChunks.end()) return;
        auto& index=bucket->second;
        const auto current=index.find(timerKey(e));
        if (current==index.end() || current->second.sequence!=e.sequence ||
            current->second.identity!=e.identity || current->second.due!=e.due) return;
        if (e.phase()==2) --fluids;
        index.erase(current);
        if (index.empty()) timerChunks.erase(bucket);
        m_events.erase(e);
    }
    bool cancel(EventKey key) {
        if (!hasScheduledTick(key)) return false;
        if (key.kind>=EventKind::Gravity) key.identity=0;
        const auto e=indexFor(key)->at(key);
        if (e.phase()==0) { m_events.erase(e); m_keys.erase(key); }
        else eraseEvent(e);
        ++stats.canceled;
        return true;
    }
    void cancelKind(Position p,EventKind kind) {
        cancel({p,0,kind});
    }
    void scheduleAt(Position p,EventKind kind,uint64_t due,uint16_t payload=0,bool replace=false,uint64_t sequence=0,uint64_t generation=0) {
        if (kind<EventKind::Gravity || kind>EventKind::Lava)
            throw std::invalid_argument("Invalid ordinary timer kind");
        const EventKey key{p,0,kind};
        if (sequence==UINT64_MAX || m_sequence==UINT64_MAX)
            throw std::overflow_error("Block event sequence overflow");
        auto& index=timerChunks[chunk(p)];
        auto it=index.lower_bound(key);
        if(it!=index.end() && !(key<it->first)) {
            if (generation && it->second.identity!=generation) return;
            if (!generation) generation=it->second.identity;
            if(!replace && it->second.due<=due){++stats.duplicates;return;}
            if (it->second.phase()==2) --fluids;
            m_events.erase(it->second);
            it=index.erase(it);
        }
        if (!sequence) sequence=++m_sequence;
        else m_sequence=std::max(sequence,m_sequence);
        if (!generation) {
            auto first=it;
            if (it!=index.begin()) {
                const auto prev=std::prev(it);
                if (prev->first.position==p && !prev->first.identity) first=prev;
            }
            generation=first!=index.end() && first->first.position==p && !first->first.identity
                ?first->second.identity:sequence;
        }
        Event e{due,p,generation,kind,0,sequence,payload};
        if(e.phase()==2)++fluids;
        m_events.insert(e);index.emplace_hint(it,key,e);
    }
    static Event phaseStart(EventKind first) {
        constexpr int low=std::numeric_limits<int>::min();
        return Event{0,{low,low,low},0,first};
    }
    bool due(EventKind first,uint64_t now) const {
        auto it=m_events.lower_bound(phaseStart(first));
        return it!=m_events.end() && it->phase()==(first>=EventKind::Water?2:1) && it->due<=now;
    }
    template<class Visit>
    void visitOrdinary(uint64_t now,size_t limit,Visit visit) const {
        auto it=m_events.lower_bound(phaseStart(EventKind::Gravity));
        for(;limit && it!=m_events.end() && it->phase()==1 && it->due<=now;++it,--limit)
            visit(*it);
    }
    Event pop(EventKind first) {
        auto it=m_events.lower_bound(phaseStart(first));
        if (it==m_events.end() || it->phase()!=(first>=EventKind::Water?2:1))
            throw std::logic_error("No event in requested phase");
        const auto e=*it;
        m_events.erase(it);
        const auto key=timerKey(e);
        if(e.phase()==2)--fluids;
        auto count=timerChunks.find(chunk(e.position));
        count->second.erase(key);
        if(count->second.empty())timerChunks.erase(count);
        recordExecution(e);
        return e;
    }
    std::vector<Event> chunkEvents(int cx,int cz) const {
        std::vector<Event> result;
        const auto found=timerChunks.find({cx,cz});
        if(found!=timerChunks.end()) {
            result.reserve(found->second.size());
            for(const auto& entry:found->second)result.push_back(entry.second);
        }
        return result;
    }
    std::vector<Event> pauseChunk(int cx,int cz,uint64_t fluidTick) {
        auto result=chunkEvents(cx,cz);
        for(auto& e:result) {
            eraseEvent(e);
            const auto now=e.phase()==2?fluidTick:m_tick;
            e.due=e.due>now?e.due-now:0;
        }
        return result;
    }
    void resumeChunk(const std::vector<Event>& events,uint64_t fluidTick) {
        for(const auto& e:events)
            scheduleAt(e.position,e.kind,e.due+(e.phase()==2?fluidTick:m_tick),e.payload,false,e.sequence,e.identity);
    }
    uint64_t tick() const { return m_tick; }
    uint64_t sequence() const { return m_sequence; }
    size_t size() const { return m_events.size(); }
    bool pendingTick() const { return m_inTick; }
    void schedule(Position p,uint64_t identity,EventKind kind,uint8_t value,uint64_t delay,uint64_t sequence=0) {
        if(!identity || kind>EventKind::Retry || value>15 || delay>std::numeric_limits<uint64_t>::max()-m_tick)
            throw std::invalid_argument("Invalid redstone event");
        EventKey key{p,identity,kind};
        // First scheduled transition wins. In particular, a short input pulse
        // must not replace an already scheduled repeater rising edge.
        if(m_keys.count(key)){++stats.duplicates;return;}
        if(sequence==UINT64_MAX || m_sequence==UINT64_MAX)throw std::overflow_error("Redstone sequence overflow");
        if(!sequence)sequence=++m_sequence;
        else m_sequence=std::max(m_sequence,sequence);
        Event e{m_tick+delay,p,identity,kind,value,sequence};
        m_events.insert(e); m_keys.emplace(key,e);
    }
    void cancel(Position p,uint64_t identity) {
        if(!identity)throw std::invalid_argument("Missing circuit identity");
        auto it=m_keys.lower_bound({p,identity,EventKind::Output});
        while(it!=m_keys.end() && it->first.position==p && it->first.identity==identity) {
            m_events.erase(it->second); it=m_keys.erase(it);++stats.canceled;
        }
    }
    // valid checks incarnation identity only. World must pause unavailable
    // chunks before advancing, rather than report their events as stale.
    template<class Valid,class Apply>
    bool advance(size_t budget,Valid&& valid,Apply&& apply) {
        if(!m_inTick) {
            if(m_tick==std::numeric_limits<uint64_t>::max()) throw std::overflow_error("Redstone tick overflow");
            ++m_tick; m_inTick=true;
        }
        while(!m_events.empty() && m_events.begin()->phase()==0 && m_events.begin()->due<=m_tick && budget) {
            const auto e=*m_events.begin();
            m_events.erase(m_events.begin()); m_keys.erase({e.position,e.identity,e.kind});
            --budget;recordExecution(e);
            if(valid(e.position,e.identity)) apply(e);
        }
        if(!m_events.empty() && m_events.begin()->phase()==0 && m_events.begin()->due<=m_tick) return false;
        m_inTick=false; return true;
    }
    struct Paused { uint64_t remaining; Event event; };
    std::vector<Paused> eventsFor(Position p,uint64_t identity) const {
        std::vector<Paused> result;
        auto it=m_keys.lower_bound({p,identity,EventKind::Output});
        while(it!=m_keys.end() && it->first.position==p && it->first.identity==identity) {
            const auto& event=it->second;
            result.push_back({event.due>m_tick?event.due-m_tick:0,event});++it;
        }
        return result;
    }
    template<class Contains>
    std::vector<Paused> pause(Contains&& contains) {
        std::vector<Paused> result;
        for(auto it=m_events.begin();it!=m_events.end();) {
            if(it->phase()!=0)break;
            if(!contains(it->position)) {++it;continue;}
            const auto event=*it;
            result.push_back({event.due>m_tick?event.due-m_tick:0,event});
            m_keys.erase({event.position,event.identity,event.kind}); it=m_events.erase(it);
        }
        return result;
    }
    void resume(const std::vector<Paused>& events) {
        for(const auto& e:events) schedule(e.event.position,e.event.identity,e.event.kind,e.event.value,e.remaining,e.event.sequence);
    }
private:
    uint64_t m_tick=0,m_sequence=0;
    bool m_inTick=false;
    std::set<Event,EventOrder> m_events;
    TimerIndex m_keys;
};

namespace Redstone {
// Recompute dirty connected wire regions from external sources, never from old
// wire power. Thus rings cannot retain a signal after the last source disappears.
// Caller stages results and publishes only after complete() becomes true.
class DustPropagation {
public:
    struct Wire { uint8_t source=0; std::vector<Position> neighbors; };
    explicit DustPropagation(std::map<Position,Wire> wires):m_wires(std::move(wires)) {}
    bool step(size_t budget) {return stepBudget(budget);}
    bool stepBudget(size_t& budget) {
        if(!m_initialized) {
            auto it=m_cursor?m_wires.upper_bound(*m_cursor):m_wires.begin();
            while(it!=m_wires.end() && budget) {
                --budget;const auto& entry=*it;m_cursor=entry.first;
                if(entry.second.source>15)throw std::invalid_argument("Invalid wire source");
                m_result[entry.first]=0;
                if(entry.second.source)m_frontier.emplace(entry.first,entry.second.source);
                ++it;
            }
            if(it!=m_wires.end())return false;
            m_initialized=true;m_cursor.reset();
        }
        while(budget && !m_frontier.empty()) {
            --budget;
            const auto entry=*m_frontier.begin(); m_frontier.erase(m_frontier.begin());
            auto& current=m_result.at(entry.first);
            if(current>=entry.second) continue;
            current=entry.second;
            if(current<=1) continue;
            for(const auto p:m_wires.at(entry.first).neighbors) {
                if(!m_wires.count(p) || m_result.at(p)>=current-1) continue;
                auto& candidate=m_frontier[p]; candidate=std::max<uint8_t>(candidate,current-1);
            }
        }
        return complete();
    }
    bool complete() const { return m_initialized && m_frontier.empty(); }
    const std::map<Position,uint8_t>& result() const {
        if(!complete()) throw std::logic_error("Wire propagation incomplete");
        return m_result;
    }
private:
    bool m_initialized=false;
    std::optional<Position> m_cursor;
    std::map<Position,Wire> m_wires;
    std::map<Position,uint8_t> m_result,m_frontier;
};
} // namespace Redstone
