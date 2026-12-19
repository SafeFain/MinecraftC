#pragma once

#include "world/RedstoneScheduler.h"

namespace Redstone {
struct Inputs {
    uint8_t rear=0,side=0;
    bool locked=false;
    bool observedChange=false;
};

// Component timing is independent of World. The owning adapter samples inputs,
// validates event incarnation, and publishes returned output/state changes only
// after the combinational network has settled.
class Device {
public:
    explicit Device(State state):m_state(state) {
        if(!state.valid())throw std::invalid_argument("Invalid redstone device");
    }
    const State& state() const {return m_state;}
    const TorchBurnout& burnout() const {return m_burnout;}
    void restoreBurnout(TorchBurnout value) {
        if(!value.valid())throw std::invalid_argument("Invalid torch burnout state");
        m_burnout=value;
    }
    void activeTick() {m_burnout.advance();}
    bool input(Inputs inputs,Position p,uint64_t identity,BlockUpdateScheduler& queue) {
        if(inputs.rear>15 || inputs.side>15)throw std::invalid_argument("Invalid redstone input");
        m_inputs=inputs;
        const auto before=encode(m_state);
        switch(m_state.kind) {
            case Kind::Torch:
                if(m_burnout.cooldown==0 && m_state.power!=torchTarget())
                    queue.schedule(p,identity,EventKind::Output,torchTarget(),2);
                break;
            case Kind::Repeater:
                m_state.locked=inputs.locked;
                if(!m_state.locked && m_state.power!=(inputs.rear?15:0))
                    queue.schedule(p,identity,EventKind::Output,inputs.rear?15:0,2*m_state.delay);
                break;
            case Kind::Comparator:
                if(m_state.power!=comparator(inputs.rear,inputs.side,m_state.alternate))
                    queue.schedule(p,identity,EventKind::Output,0,2);
                break;
            case Kind::Observer:
                if(inputs.observedChange && !m_observerPending && !m_state.power) {
                    m_observerPending=true;
                    queue.schedule(p,identity,EventKind::Output,15,2);
                }
                break;
            case Kind::Lamp:
                if(inputs.rear) {queue.cancel(p,identity);m_state.power=15;}
                else if(m_state.power)queue.schedule(p,identity,EventKind::LampOff,0,4);
                break;
            default: break;
        }
        return before!=encode(m_state);
    }
    bool apply(const Event& event,BlockUpdateScheduler& queue) {
        const auto before=encode(m_state);
        switch(m_state.kind) {
            case Kind::Torch: {
                if(m_burnout.cooldown)break;
                const auto target=torchTarget();
                if(m_state.power && !target && m_burnout.recordOff())
                    queue.schedule(event.position,event.identity,EventKind::Retry,0,160);
                m_state.power=target;
                break;
            }
            case Kind::Repeater:
                if(m_state.locked)break;
                // A scheduled rising edge survives a short on-pulse. A falling
                // edge must recheck the input so a short off-pulse is filtered.
                if(event.value || !m_inputs.rear)m_state.power=event.value;
                // Preserve the scheduled rising edge even if its input already
                // fell. The following falling edge gets a full configured delay.
                input(m_inputs,event.position,event.identity,queue);
                break;
            case Kind::Comparator:
                m_state.power=comparator(m_inputs.rear,m_inputs.side,m_state.alternate);
                break;
            case Kind::Observer:
                if(event.kind==EventKind::ObserverOff) {m_state.power=0;m_observerPending=false;}
                else {
                    m_state.power=15;
                    queue.schedule(event.position,event.identity,EventKind::ObserverOff,0,2);
                }
                break;
            case Kind::Lamp:
                if(!m_inputs.rear)m_state.power=0;
                break;
            default: break;
        }
        return before!=encode(m_state);
    }
    bool observerPending() const {return m_observerPending;}
    void restoreObserverPending(bool value) {m_observerPending=value;}
private:
    uint8_t torchTarget() const {return static_cast<uint8_t>(m_inputs.rear || m_burnout.cooldown?0:15);}
    friend class TransitionGuard;
    State m_state;
    Inputs m_inputs;
    TorchBurnout m_burnout;
    bool m_observerPending=false;
};

// Inputs are frozen throughout the due-event phase. Device::apply can only
// reschedule its own incarnation, so this device and its pending transitions
// form the complete feedback state. No wire output is exposed until it settles.
class TransitionGuard {
    using Paused=BlockUpdateScheduler::Paused;
    struct Snapshot {
        std::array<uint64_t,12> fields{};
        uint64_t hash=14695981039346656037ULL;
        Snapshot(const Device& device,const std::vector<Paused>& events) {
            const auto& in=device.m_inputs;
            const auto& heat=device.m_burnout;
            fields[0]=encode(device.state()) | (uint64_t(in.rear)<<16) | (uint64_t(in.side)<<24) |
                (uint64_t(in.locked)<<32) | (uint64_t(in.observedChange)<<33) |
                (uint64_t(device.observerPending())<<34);
            fields[1]=heat.cooldown | (uint64_t(heat.count)<<16);
            for(size_t i=0;i<heat.count;++i)fields[2]|=uint64_t(heat.ages[i])<<(8*i);
            // Kind breaks ties before sequence. Each incarnation has at most
            // one event of each kind. Absolute registration IDs cannot affect
            // the local transition and would obscure a repeated state.
            for(const auto& entry:events) {
                const auto& e=entry.event;
                const size_t i=4+2*size_t(e.kind);
                fields.at(i)=e.due;
                fields.at(i+1)=1 | (uint64_t(e.value)<<8) | (uint64_t(e.payload)<<16);
            }
            for(const auto value:fields)hash=(hash^value)*1099511628211ULL;
        }
    };
    struct Chain {
        Device stable;
        std::vector<Paused> original;
        Snapshot checkpoint;
        uint64_t span=1,steps=0;
    };
    std::map<std::pair<Position,uint64_t>,Chain> chains;
public:
    enum class Result { Pending, Unchanged, Publish, Cycle };
    uint64_t cycles=0;

    template<class Apply>
    Result advance(Device& device,const Event& event,BlockUpdateScheduler& queue,Apply apply) {
        const auto key=std::pair{event.position,event.identity};
        auto chain=chains.find(key);
        const auto before=device;
        auto prior=chain==chains.end()?queue.eventsFor(key.first,key.second):std::vector<Paused>{};
        apply(device,event,queue);
        const auto after=queue.eventsFor(key.first,key.second);
        const bool pending=std::any_of(after.begin(),after.end(),[](const auto& e){return !e.remaining;});
        if(!pending) {
            const auto& stable=chain==chains.end()?before:chain->second.stable;
            const bool changed=encode(stable.state())!=encode(device.state());
            if(chain!=chains.end())chains.erase(chain);
            return changed?Result::Publish:Result::Unchanged;
        }
        if(chain==chains.end()) {
            prior.push_back({0,event});
            const Snapshot start(before,prior);
            chain=chains.emplace(key,Chain{before,std::move(prior),start}).first;
        }
        // Brent's cycle detection retains a single comparison point even
        // across arbitrarily many work slices. A hash hit alone never fires.
        auto& work=chain->second;
        const Snapshot next(device,after);
        if(next.hash==work.checkpoint.hash && next.fields==work.checkpoint.fields) {
            device=work.stable;
            queue.cancel(key.first,key.second);
            for(auto& saved:work.original)if(!saved.remaining)saved.remaining=1;
            queue.resume(work.original);
            chains.erase(chain);
            ++cycles;
            return Result::Cycle;
        }
        if(++work.steps==work.span) {
            work.checkpoint=next;
            work.steps=0;
            if(work.span<=UINT64_MAX/2)work.span*=2;
        }
        return Result::Pending;
    }
};
} // namespace Redstone
