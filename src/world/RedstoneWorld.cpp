#include "world/WorldBlocks.h"
#include "threading/ParallelRead.h"
#include "debug/Log.h"
#include "game/DimensionRules.h"
#include "world/WorldStorage.h"
#include "world/RedstoneBlocks.h"
#include "world/RedstoneWiring.h"
#include "world/BlockEntityLogic.h"
#include "world/RedstonePersistence.h"
#include "world/NetherPortal.h"
#include <limits>
#include <climits>
#include <utility>

using Redstone::Position;
using Redstone::Face;
using Redstone::Kind;

namespace {
bool observableChange(BlockId previous,BlockId current) {
    const auto old=Redstone::blockState(previous),next=Redstone::blockState(current);
    if(old && next && old->kind==Kind::Repeater && next->kind==Kind::Repeater) {
        auto a=*old,b=*next;a.locked=b.locked=false;
        return Redstone::encode(a)!=Redstone::encode(b);
    }
    return previous!=current;
}
class FlagScope {
public:
    explicit FlagScope(bool& flag):m_flag(flag),m_previous(flag) {m_flag=true;}
    ~FlagScope() {m_flag=m_previous;}
    FlagScope(const FlagScope&)=delete;
    FlagScope& operator=(const FlagScope&)=delete;
private:
    bool& m_flag;
    bool m_previous;
};
}

void WorldBlocks::registerRedstone(const glm::ivec3& p,BlockId id,bool notifyObservers,const std::vector<uint8_t>* saved) {
    const auto key=Redstone::position(p);
    if(!m_redstone.publishing) {
        const auto existing=m_redstone.nodes.find(key);
        if(existing!=m_redstone.nodes.end()) {
            m_scheduler.cancel(key,existing->second.identity);
            m_redstone.forgetComponent(key);
            m_redstone.nodes.erase(existing);
        }
        if(const auto state=Redstone::blockState(id)) {
            if(m_redstone.nextIdentity==std::numeric_limits<uint64_t>::max())throw std::overflow_error("Redstone identity overflow");
            m_redstone.rememberComponent(key,state->kind);
            auto inserted=m_redstone.nodes.emplace(key,RedstoneWorldState::Node{++m_redstone.nextIdentity,Redstone::Device(*state),{},false});
            if(saved && !saved->empty()) {
                auto& node=inserted.first->second;const auto snapshot=Redstone::decodeSnapshot(*saved);
                node.device.restoreBurnout(snapshot.burnout);node.device.restoreObserverPending(snapshot.observerPending);
                for(const auto& event:snapshot.events)node.suspended.push_back({event.remaining,{0,key,node.identity,event.kind,event.value,event.sequence}});
            }
            auto& node=inserted.first->second;
            if(state->kind==Kind::Observer && state->power && std::none_of(node.suspended.begin(),node.suspended.end(),[](const auto& event){return event.event.kind==Redstone::EventKind::ObserverOff;})) {
                // A moved powered observer has a fresh incarnation; its old
                // scheduled tick cannot follow its coordinate. Never latch it.
                node.device.restoreObserverPending(true);
                node.suspended.push_back({2,{0,key,node.identity,Redstone::EventKind::ObserverOff,0,0}});
            }
        }
    }
    DoorState door;
    if(decodeDoor(id,door)||id==BlockId::TNT) {
        m_redstone.consumers.insert(key);
        m_redstone.consumerChecks.insert(key);
    } else {
        m_redstone.consumers.erase(key);
        m_redstone.consumerChecks.erase(key);
    }
    const auto chunk=std::make_pair(worldToChunkX(p.x),worldToChunkZ(p.z));
    if(m_redstone.nodes.count(key) || m_redstone.consumers.count(key))m_redstone.components[chunk].insert(key);
    else {
        const auto found=m_redstone.components.find(chunk);
        if(found!=m_redstone.components.end()){found->second.erase(key);if(found->second.empty())m_redstone.components.erase(found);}
    }
    if(notifyObservers && !m_redstone.publishing)notifyRedstoneObservers(key);
}
void WorldBlocks::notifyRedstoneObservers(Position key) {
    for(uint8_t face=0;face<6;++face) {
        const auto neighbor=key+Redstone::offset(static_cast<Face>(face));
        const auto found=m_redstone.nodes.find(neighbor);
        if(found==m_redstone.nodes.end())continue;
        if(!getLoadedBlock(neighbor.x,neighbor.y,neighbor.z))continue;
        auto& node=found->second;const auto state=node.device.state();
        if(!node.active && std::none_of(getSimulationChunks().begin(),getSimulationChunks().end(),[&](const Chunk* chunk){return chunk->cx==worldToChunkX(neighbor.x) && chunk->cz==worldToChunkZ(neighbor.z);}))continue;
        if(state.kind==Kind::Observer && neighbor+Redstone::offset(Redstone::opposite(state.facing))==key) {
            m_redstone.checks.insert(neighbor);
            node.device.input({0,0,false,true},neighbor,node.identity,m_scheduler);
            if(node.blocked) {
                const auto pending=m_scheduler.eventsFor(neighbor,node.identity);
                m_scheduler.cancel(neighbor,node.identity);
                for(const auto& event:pending)if(std::none_of(node.suspended.begin(),node.suspended.end(),[&](const auto& saved){return saved.event.kind==event.event.kind;}))node.suspended.push_back(event);
            }
            Redstone::CircuitSnapshot snapshot;snapshot.observerPending=node.device.observerPending();
            const auto events=node.active && !node.blocked?m_scheduler.eventsFor(neighbor,node.identity):node.suspended;
            for(const auto& event:events)snapshot.events.push_back({event.event.kind,static_cast<uint16_t>(event.remaining),event.event.value,event.event.sequence});
            m_persistence.setCircuitState(Redstone::vector(neighbor),Redstone::encodeSnapshot(snapshot));
        }
    }
}
void WorldBlocks::redstoneChanged(const glm::ivec3& p,BlockId previous,BlockId current) {
    if(!m_redstone.publishing) {
        // External edits are observed immediately, independently of any staged
        // internal transition at this position.
        m_redstone.observations.erase(Redstone::position(p));
    }
    if(!m_redstone.publishing || !Redstone::blockState(current) ||
       Redstone::blockState(current)->kind!=Kind::Dust)
        m_redstone.invalidateTopology(Redstone::position(p));
    m_redstone.containerSignals.erase(Redstone::position(p));
    registerRedstone(p,current,observableChange(previous,current));
    if(!m_redstone.publishing)m_persistence.setCircuitState(p,{});
    if(m_redstone.nodes.empty() && m_redstone.consumers.empty())return;
    const auto state=Redstone::blockState(current);
    if(!m_redstone.publishing || !state || state->kind!=Kind::Dust) {
        m_redstone.invalidateDust(Redstone::position(p));
    }
    if(!m_redstone.publishing) {
        const auto key=Redstone::position(p);
        m_redstone.signalChanged(key);
        // A step or side connection can redirect an already powered wire
        // without changing its strength. Wake that wire's recipients too.
        if(!m_redstone.devices.empty() || !m_redstone.consumers.empty()) {
            for(int dx=-1;dx<=1;++dx)for(int dz=-1;dz<=1;++dz) {
                if(dx && dz)continue;
                for(int dy=-1;dy<=1;++dy) {
                    const auto q=key+Position{dx,dy,dz};
                    if(q==key)continue;
                    const auto it=m_redstone.nodes.find(q);
                    if(it!=m_redstone.nodes.end() && it->second.device.state().kind==Kind::Dust)
                        m_redstone.signalChanged(q);
                }
            }
        }
    }
    // A newly attached source must also discover naturally generated door/TNT
    // recipients without a whole-world voxel scan.
    for(uint8_t a=0;a<6;++a)for(int b=-1;b<6;++b) {
        auto q=p+faceOffset(static_cast<FaceDir>(a));
        if(b>=0)q+=faceOffset(static_cast<FaceDir>(b));
        const auto block=getLoadedBlock(q.x,q.y,q.z);if(!block)continue;
        DoorState door;if(decodeDoor(*block,door)||*block==BlockId::TNT) {
            const auto recipient=Redstone::position(q);
            if(m_redstone.consumers.insert(recipient).second)
                m_redstone.consumerChecks.insert(recipient);
            m_redstone.components[{worldToChunkX(q.x),worldToChunkZ(q.z)}].insert(recipient);
        }
    }
}

uint8_t WorldBlocks::redstoneOutput(const glm::ivec3& p,Face face,bool wire,bool& known) const {
    if(!dimensionRules(dimension()).contains(p.y))return 0;
    const auto loaded=getLoadedBlock(p.x,p.y,p.z);
    if(!loaded){known=false;return 0;}
    ButtonState button;
    if(decodeButton(*loaded,button))return button.pressed?15:0;
    auto state=Redstone::blockState(*loaded);
    const auto live=m_redstone.nodes.find(Redstone::position(p));
    if(m_redstone.evaluating && live!=m_redstone.nodes.end())state=live->second.device.state();
    if(!state)return 0;
    if(state->kind==Kind::Dust) {
        if(wire || face==Face::Up || (state->alternate && face!=Face::Down))return 0;
        if(m_redstone.frozenDust.count(Redstone::position(p)))known=false;
        if(face!=Face::Down) {
            const auto shape=Redstone::connections(Redstone::position(p),state->alternate,[&](Position q){
                const auto id=getLoadedBlock(q.x,q.y,q.z);
                if(!id && dimensionRules(dimension()).contains(q.y))known=false;
                return id.value_or(BlockId::AIR);
            });
            if(!(shape.mask&(1u<<(unsigned(face)-2))))return 0;
        }
        return state->power;
    }
    return Redstone::output(*state,face,Redstone::opposite(state->facing)).weak;
}
uint8_t WorldBlocks::redstoneConducted(const glm::ivec3& p,bool strongOnly,bool& known) const {
    const auto conductor=getLoadedBlock(p.x,p.y,p.z);
    if(!conductor){if(dimensionRules(dimension()).contains(p.y))known=false;return 0;}
    if(!Redstone::conductive(*conductor))return 0;
    uint8_t power=0;
    for(uint8_t raw=0;raw<6;++raw) {
        const auto direction=static_cast<Face>(raw);
        const auto source=p+Redstone::vector(Redstone::offset(direction));
        const auto input=getLoadedBlock(source.x,source.y,source.z);
        if(!input){if(dimensionRules(dimension()).contains(source.y))known=false;continue;}
        ButtonState button;
        if(decodeButton(*input,button)) {
            if(button.pressed && source-faceOffset(button.attachment)==p)power=15;
            continue;
        }
        auto state=Redstone::blockState(*input);
        const auto live=m_redstone.nodes.find(Redstone::position(source));
        if(m_redstone.evaluating && live!=m_redstone.nodes.end())state=live->second.device.state();
        if(state) {
            // Redstone blocks activate components directly, but never charge
            // an adjacent conductor. Conductors do not charge other conductors.
            if(state->kind==Kind::Block)continue;
            const auto face=Redstone::opposite(direction);
            if(strongOnly || state->kind==Kind::Lever)power=std::max(power,Redstone::output(*state,face,Redstone::opposite(state->facing)).strong);
            else power=std::max(power,redstoneOutput(source,face,false,known));
        }
    }
    return power;
}
uint8_t WorldBlocks::redstoneReceived(const glm::ivec3& p,bool wire,bool& known) const {
    uint8_t power=0;
    const auto receiver=Redstone::blockState(getBlock(p.x,p.y,p.z));
    for(uint8_t raw=0;raw<6;++raw) {
        const auto direction=static_cast<Face>(raw);
        if(receiver && receiver->kind==Kind::Piston && direction==receiver->facing)continue;
        const auto q=p+Redstone::vector(Redstone::offset(direction));
        power=std::max(power,redstoneOutput(q,Redstone::opposite(direction),wire,known));
        const auto cell=getLoadedBlock(q.x,q.y,q.z);
        if(cell && Redstone::conductive(*cell))power=std::max(power,redstoneConducted(q,wire,known));
    }
    return power;
}

void WorldBlocks::touchRedstoneOre(const glm::ivec3& p) {
    const auto id=getLoadedBlock(p.x,p.y,p.z);
    if(id && Redstone::native(*id) && Redstone::ore(Redstone::nativeSlot(*id)) && !Redstone::litOre(*id))
        setBlock(p.x,p.y,p.z,static_cast<BlockId>(unsigned(*id)+2));
}
bool WorldBlocks::placeRedstone(const glm::ivec3& p,BlockId id) {
    const auto state=Redstone::blockState(id);if(!state)return false;
    if(!dimensionRules(dimension()).contains(p.y) || getLoadedBlock(p.x,p.y,p.z)!=BlockId::AIR)return false;
    if (Redstone::thin(state->kind)) return placePlayerBlock(p,id);
    setBlock(p.x,p.y,p.z,id);return true;
}
bool WorldBlocks::interactRedstone(const glm::ivec3& p) {
    touchRedstoneOre(p);
    const auto queued=m_redstone.externalEdits.find(Redstone::position(p));
    auto state=Redstone::blockState(queued==m_redstone.externalEdits.end()?getBlock(p.x,p.y,p.z):queued->second);if(!state)return false;
    switch(state->kind) {
        case Kind::Lever:case Kind::Comparator:case Kind::Dust:state->alternate=!state->alternate;break;
        case Kind::Repeater:state->delay=static_cast<uint8_t>(state->delay%4+1);break;
        default:return false;
    }
    setBlock(p.x,p.y,p.z,Redstone::block(*state));
    m_interactionSounds.push_back({p,false,state->alternate,true});return true;
}
void WorldBlocks::publishRedstone(Position p,const Redstone::State& state) {
    const auto id=Redstone::block(state);
    const auto previous=getLoadedBlock(p.x,p.y,p.z);
    if(!previous)return;
    if(state.kind!=Kind::Dust && state.kind!=Kind::Lamp) {
        m_redstone.invalidateDust(p);
    }
    // Only propagation and scheduled outputs can change transmitted power.
    // Sampling itself may update a repeater lock but never its output.
    if(state.kind==Kind::Dust || m_redstone.phase==RedstoneWorldState::Phase::Events)
        m_redstone.signalChanged(p);
    if(*previous==id){m_redstone.staged.erase(p);return;}
    m_redstone.observations.emplace(p,*previous);
    m_redstone.staged[p]=id;
}

bool WorldBlocks::tickRedstone(RedstoneWorkBudget budget) {
    if(m_replicaMode)return true;
    FlagScope evaluating(m_redstone.evaluating);
    size_t work=budget.propagation;
    const auto& active=m_redstone.activeChunks;
    const auto scan=[&](auto& entries,std::optional<Position>& cursor,const auto& visit) {
        auto it=cursor?entries.upper_bound(*cursor):entries.begin();
        while(it!=entries.end() && work) {
            --work;const auto key=it->first;cursor=key;visit(*it);it=entries.upper_bound(key);
        }
        if(it!=entries.end())return false;
        cursor.reset();return true;
    };
    if(m_redstone.phase==RedstoneWorldState::Phase::Lifecycle) {
        // Keep the same coordinate order across slices. Only insertion and
        // changes to chunk membership can change a node's active state.
        auto& pending=m_redstone.pendingLifecycle;
        while(!pending.empty()) {
            if(!work)return false;
            --work;
            const auto p=*pending.begin();
            pending.erase(pending.begin());
            m_redstone.enqueue(p);
            auto it=m_redstone.nodes.find(p);
            if(it==m_redstone.nodes.end())continue;
            auto& node=it->second;
            const bool loaded=active.contains({worldToChunkX(p.x),worldToChunkZ(p.z)});
            if(node.active==loaded) {
                // A neighboring chunk can change from unknown to empty.
                // Even without a component on that side, the wire must
                // re-evaluate its inputs and thaw its connected receivers.
                if(loaded && node.device.state().kind==Kind::Dust) {
                    m_redstone.invalidateTopology(p);
                    m_redstone.invalidateDust(p);
                }
                continue;
            }
            if(!node.blocked) {
                if(loaded) {
                    m_scheduler.resume(node.suspended);
                    node.suspended.clear();
                } else {
                    node.suspended=m_scheduler.eventsFor(p,node.identity);
                    m_scheduler.cancel(p,node.identity);
                }
            }
            node.active=loaded;
            m_redstone.signalChanged(p);
            m_redstone.invalidateTopology(p);
            m_redstone.invalidateDust(p);
        }
        if(budget.referenceScan) {
            m_redstone.checks=m_redstone.devices;
            m_redstone.consumerChecks=m_redstone.consumers;
        }
        m_redstone.phase=RedstoneWorldState::Phase::Inputs;
        if(budget.expired())return false;
    }
    auto settle=[&]()->bool {
        if(!m_redstone.dirty)return true;
        if(!m_redstone.graph) {
            m_redstone.graph=std::make_unique<RedstoneWorldState::GraphBuild>();
            auto& graph=*m_redstone.graph;
            if(m_redstone.fullGraph)m_redstone.topology.clear();
            graph.local=!m_redstone.fullGraph && m_redstone.frozenDust.empty();
            if (graph.local) graph.frontier=m_redstone.dirtyDust;
        }
        auto& build=*m_redstone.graph;auto& wires=build.wires;auto& uncertain=build.uncertain;
        using Stage=RedstoneWorldState::GraphBuild::Stage;
        if(build.stage==Stage::Nodes) {
            struct WireShape {
                Position p;
                bool known=true;
                struct Side {
                    uint8_t candidates=0;
                    BlockId above=BlockId::AIR,beside=BlockId::AIR;
                };
                std::array<Side,4> sides{};
            };
            std::vector<WireShape> shapes;
            auto visitWire=[&](const auto& entry) {
                ++m_redstone.graphVisits;
                const auto& node=entry.second;const auto p=entry.first;
                if(!node.active || node.device.state().kind!=Kind::Dust)return;
                if(m_redstone.frozenDust.contains(p))m_redstone.signalChanged(p);
                // Walk potential edges in both directions. Removing a step or
                // changing a side connection can split the previous component.
                if (build.local) {
                    for (uint8_t side=2;side<6;++side) for(int dy=-1;dy<=1;++dy) {
                        const auto q=p+Redstone::offset(static_cast<Face>(side))+Position{0,dy,0};
                        if (!build.visited.count(q) && m_redstone.nodes.count(q)) build.frontier.insert(q);
                    }
                }
                bool known=true;
                auto& wire=wires[p];wire.source=redstoneReceived(Redstone::vector(p),true,known);
                if(node.device.state().alternate) {if(!known){uncertain.insert(p);build.pending.insert(p);}return;}
                const auto cached=m_redstone.topology.find(p);
                if(cached!=m_redstone.topology.end()) {
                    ++m_redstone.topologyHits;
                    wire.neighbors=cached->second;
                    for(const auto target:wire.neighbors) {
                        build.adjacency[p].push_back(target);
                        build.adjacency[target].push_back(p);
                    }
                    if(!known){uncertain.insert(p);build.pending.insert(p);}
                    return;
                }
                ++m_redstone.topologyBuilds;
                WireShape shape{p};
                for(uint8_t side=2;side<6;++side) {
                    const auto q=p+Redstone::offset(static_cast<Face>(side));
                    auto& edge=shape.sides[side-2];
                    for(int height=-1;height<=1;++height) {
                        const auto found=m_redstone.nodes.find(q+Position{0,height,0});
                        if(found==m_redstone.nodes.end() || found->second.device.state().kind!=Kind::Dust ||
                           found->second.device.state().alternate)continue;
                        if(!found->second.active){known=false;continue;}
                        edge.candidates|=uint8_t(1u<<(height+1));
                    }
                    if(edge.candidates&5) {
                        const auto above=getLoadedBlock(p.x,p.y+1,p.z),beside=getLoadedBlock(q.x,q.y,q.z);
                        if(!above || !beside) {
                            known=false;
                            edge.candidates&=2;
                        } else {
                            edge.above=*above;
                            edge.beside=*beside;
                        }
                    }
                }
                shape.known=known;
                shapes.push_back(shape);
            };
            bool finished=true;
            if (build.local) {
                while (!build.frontier.empty() && work) {
                    --work;
                    const auto q=*build.frontier.begin();
                    build.frontier.erase(build.frontier.begin());
                    build.visited.insert(q);
                    const auto it=m_redstone.nodes.find(q);
                    if (it!=m_redstone.nodes.end()) visitWire(*it);
                }
                finished=build.frontier.empty();
            } else finished=scan(m_redstone.nodes,build.cursor,visitWire);
            // Snapshot only cache misses from this bounded scan. Geometry uses
            // frozen block definitions; graph mutation stays on the owner.
            std::vector<std::vector<Position>> edges(shapes.size());
            ParallelRead::run(m_threadPool,shapes.size(),64,[&](size_t i) {
                const auto& shape=shapes[i];
                for(uint8_t side=2;side<6;++side) {
                    const auto& edge=shape.sides[side-2];
                    if(!edge.candidates)continue;
                    const auto q=shape.p+Redstone::offset(static_cast<Face>(side));
                    if((edge.candidates&1) && !blockCollisionBoxes(edge.beside).count)
                        edges[i].push_back(q+Position{0,-1,0});
                    if(edge.candidates&2)edges[i].push_back(q);
                    if((edge.candidates&4) && !isFullCollisionBlock(edge.above) &&
                       blockSupportsFace(edge.beside,FaceDir::TOP))edges[i].push_back(q+Position{0,1,0});
                }
            });
            for(size_t i=0;i<shapes.size();++i) {
                const auto p=shapes[i].p;
                auto& neighbors=wires.at(p).neighbors;
                neighbors=std::move(edges[i]);
                for(const auto target:neighbors) {
                    build.adjacency[p].push_back(target);
                    build.adjacency[target].push_back(p);
                }
                if(!shapes[i].known){uncertain.insert(p);build.pending.insert(p);}
                else m_redstone.topology.emplace(p,neighbors);
            }
            if(!finished)return false;
            build.stage=Stage::Boundary;
        }
        if(build.stage==Stage::Boundary) {
            while(!build.pending.empty() && work) {
                --work;const auto p=*build.pending.begin();build.pending.erase(build.pending.begin());
                for(const auto neighbor:build.adjacency[p])if(uncertain.insert(neighbor).second)build.pending.insert(neighbor);
            }
            if(!build.pending.empty())return false;
            m_redstone.frozenDust=std::move(uncertain);build.stage=Stage::Prune;
        }
        if(build.stage==Stage::Prune) {
            auto it=build.cursor?m_redstone.frozenDust.upper_bound(*build.cursor):m_redstone.frozenDust.begin();
            while(it!=m_redstone.frozenDust.end() && work) {
                --work;build.cursor=*it;
                m_redstone.signalChanged(*it);
                wires.erase(*it++);
            }
            if(it!=m_redstone.frozenDust.end())return false;
            build.cursor.reset();m_redstone.propagation=std::make_unique<Redstone::DustPropagation>(std::move(wires));build.stage=Stage::Propagate;
        }
        if(build.stage==Stage::Propagate) {
            if(!m_redstone.propagation->stepBudget(work))return false;
            build.stage=Stage::Publish;
        }
        if(!scan(m_redstone.propagation->result(),build.cursor,[&](const auto& entry) {
            auto& node=m_redstone.nodes.at(entry.first);auto state=node.device.state();
            if(state.power==entry.second)return;
            state.power=entry.second;node.device=Redstone::Device(state);publishRedstone(entry.first,state);
        }))return false;
        m_redstone.dirtyDust.clear();
        m_redstone.fullGraph=false;
        m_redstone.propagation.reset();m_redstone.graph.reset();m_redstone.dirty=false;
        return true;
    };
    // The cursor belongs to the current phase only. A recipient inserted
    // during event execution must be visible even before the old cursor.
    const auto scanDevices=[&](const auto& visit) {
        const auto& positions=m_redstone.checks;
        auto& cursor=m_redstone.cursor;
        auto it=cursor?positions.upper_bound(*cursor):positions.begin();
        while(it!=positions.end()) {
            if(!work)return false;
            --work;
            cursor=*it++;
            visit(*m_redstone.nodes.find(*cursor));
        }
        cursor.reset();
        return true;
    };
    const auto sample=[&](bool age) {
        return scanDevices([&](auto& entry) {
            auto& node=entry.second;if(!node.active)return;
            ++m_redstone.deviceSamples;
            const auto state=node.device.state();const auto p=Redstone::vector(entry.first);
            bool known=true;Redstone::Inputs inputs;
            if(state.kind==Kind::Torch) {
                const auto support=p-Redstone::vector(Redstone::offset(state.facing));
                inputs.rear=redstoneOutput(support,state.facing,false,known);
                inputs.rear=std::max(inputs.rear,redstoneConducted(support,false,known));
            }
            else if(state.kind==Kind::Repeater || state.kind==Kind::Comparator) {
                const auto rear=p-Redstone::vector(Redstone::offset(state.facing));
                inputs.rear=redstoneOutput(rear,state.facing,false,known);
                const auto behind=getLoadedBlock(rear.x,rear.y,rear.z);
                if(behind && Redstone::conductive(*behind))inputs.rear=std::max(inputs.rear,redstoneConducted(rear,false,known));
                for(uint8_t side=2;side<6;++side) {
                    const auto face=static_cast<Face>(side);if(face==state.facing || face==Redstone::opposite(state.facing))continue;
                    const auto q=p+Redstone::vector(Redstone::offset(face));
                    const auto strength=redstoneOutput(q,Redstone::opposite(face),false,known);
                    const auto source=getLoadedBlock(q.x,q.y,q.z);const auto diode=source?Redstone::blockState(*source):std::nullopt;
                    if(diode && (diode->kind==Kind::Dust || diode->kind==Kind::Repeater || diode->kind==Kind::Comparator || diode->kind==Kind::Block))
                        inputs.side=std::max(inputs.side,strength);
                    if(diode && (diode->kind==Kind::Repeater || diode->kind==Kind::Comparator) && strength)inputs.locked=true;
                }
                if(state.kind==Kind::Comparator) {
                    auto containerPosition=rear;
                    auto container=static_cast<const WorldBlocks*>(this)->getBlockEntity(rear);
                    if(!container && behind && Redstone::conductive(*behind) && inputs.rear<15) {
                        const auto farther=rear-Redstone::vector(Redstone::offset(state.facing));
                        if(!getLoadedBlock(farther.x,farther.y,farther.z) && dimensionRules(dimension()).contains(farther.y))known=false;
                        else {containerPosition=farther;container=static_cast<const WorldBlocks*>(this)->getBlockEntity(farther);}
                    }
                    if(container && (container->type==BlockEntityType::Chest || container->type==BlockEntityType::Furnace || container->type==BlockEntityType::BrewingStand)) {
                        const auto key=Redstone::position(containerPosition);
                        auto cached=m_redstone.containerSignals.find(key);
                        if(cached==m_redstone.containerSignals.end()) {
                            std::vector<Redstone::Slot> slots;
                            for(int i=0;i<containerStackCount(container->type);++i) {const auto* stack=containerStack(*container,i);slots.push_back({stack->count,stack->empty()?uint8_t(64):getItemProps(stack->id).maxStack});}
                            cached=m_redstone.containerSignals.emplace(key,Redstone::fullness(slots)).first;
                        }
                        inputs.rear=cached->second;
                    }
                }
            } else if(state.kind==Kind::Lamp || state.kind==Kind::Piston)inputs.rear=redstoneReceived(p,false,known);
            else if(state.kind==Kind::Observer) {
                const auto front=p-Redstone::vector(Redstone::offset(state.facing));
                known=!dimensionRules(dimension()).contains(front.y)||getLoadedBlock(front.x,front.y,front.z).has_value();
            }
            else {if(age && !node.blocked)node.device.activeTick();return;}
            if(!known && !node.blocked) {
                node.suspended=m_scheduler.eventsFor(entry.first,node.identity);m_scheduler.cancel(entry.first,node.identity);node.blocked=true;
            } else if(known && node.blocked) {
                m_scheduler.resume(node.suspended);node.suspended.clear();node.blocked=false;
            }
            if(known && node.device.input(inputs,entry.first,node.identity,m_scheduler) && state.kind!=Kind::Lamp)
                publishRedstone(entry.first,node.device.state());
            if(age && !node.blocked)node.device.activeTick();
        });
    };
    if(m_redstone.phase==RedstoneWorldState::Phase::Inputs) {
        if(!settle())return false;
        m_redstone.phase=RedstoneWorldState::Phase::InputSample;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::InputSample) {
        if(!sample(true))return false;
        m_redstone.phase=RedstoneWorldState::Phase::Events;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Events) {
        if(!m_scheduler.advance(budget.events,[&](Position p,uint64_t identity) {
            const auto node=m_redstone.nodes.find(p);
            return node!=m_redstone.nodes.end() && node->second.identity==identity;
        },[&](const Redstone::Event& event) {
            auto& node=m_redstone.nodes.at(event.position);
            m_redstone.checks.insert(event.position);
            using Result=Redstone::TransitionGuard::Result;
            const auto result=m_redstone.transitions.advance(node.device,event,m_scheduler,
                [](auto& device,const auto& e,auto& queue){device.apply(e,queue);});
            if(result==Result::Cycle) {
                LOG_WARN("Repeated circuit state at tick "<<m_scheduler.tick()<<" position "
                         <<event.position.x<<','<<event.position.y<<','<<event.position.z);
            }
            if(result==Result::Publish && node.device.state().kind!=Kind::Lamp)
                publishRedstone(event.position,node.device.state());
        }))return false;
        m_redstone.phase=RedstoneWorldState::Phase::Outputs;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Outputs) {
        if(!settle())return false;
        m_redstone.phase=RedstoneWorldState::Phase::OutputSample;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::OutputSample) {
        if(!sample(false))return false;
        m_redstone.phase=RedstoneWorldState::Phase::Lamps;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Lamps) {
        if(!scanDevices([&](const auto& entry) {
            const auto& node=entry.second;const auto state=node.device.state();
            if(!node.active || node.blocked)return;
            if(state.kind==Kind::Lamp)publishRedstone(entry.first,state);
            if(state.kind==Kind::Piston && !pistonReserved(Redstone::vector(entry.first))) {
                bool known=true;const bool powered=redstoneReceived(Redstone::vector(entry.first),false,known)>0;
                if(known && powered!=(state.power!=0))m_redstone.pistonRequests.push_back({entry.first,powered});
            }
        }))return false;
        m_redstone.phase=RedstoneWorldState::Phase::Consumers;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Consumers) {
        auto& pending=m_redstone.consumerChecks;
        while(!pending.empty()) {
            if(!work)return false;
            --work;
            ++m_redstone.consumerVisits;
            const auto p=*pending.begin();
            pending.erase(pending.begin());
            if(active.contains({worldToChunkX(p.x),worldToChunkZ(p.z)}))
                m_redstone.readyConsumers.push_back(p);
        }
        m_redstone.cursor.reset();m_redstone.phase=RedstoneWorldState::Phase::Observations;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Observations) {
        if(!scan(m_redstone.observations,m_redstone.cursor,[&](const auto& entry) {
            const auto staged=m_redstone.staged.find(entry.first);
            const auto current=staged!=m_redstone.staged.end()?std::optional<BlockId>(staged->second):getLoadedBlock(entry.first.x,entry.first.y,entry.first.z);
            if(current && observableChange(entry.second,*current))notifyRedstoneObservers(entry.first);
        }))return false;
        m_redstone.observations.clear();m_redstone.phase=RedstoneWorldState::Phase::Snapshots;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Snapshots) {
        if(!scanDevices([&](const auto& entry) {
            const auto& node=entry.second;
            Redstone::CircuitSnapshot snapshot;snapshot.burnout=node.device.burnout();snapshot.observerPending=node.device.observerPending();
            const auto events=node.active && !node.blocked?m_scheduler.eventsFor(entry.first,node.identity):node.suspended;
            for(const auto& event:events)snapshot.events.push_back({event.event.kind,static_cast<uint16_t>(event.remaining),event.event.value,event.event.sequence});
            m_persistence.setCircuitState(Redstone::vector(entry.first),Redstone::encodeSnapshot(snapshot));
            // Remaining times and burnout history are measured in active ticks.
            // Suspended devices are woken by chunk membership changes.
            if(node.active && !node.blocked &&
               (!events.empty() || snapshot.burnout.count || snapshot.burnout.cooldown))
                m_redstone.nextChecks.insert(entry.first);
        }))return false;
        m_redstone.checks.swap(m_redstone.nextChecks);
        m_redstone.nextChecks.clear();
        m_redstone.phase=RedstoneWorldState::Phase::Motions;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Motions) {
        while(m_redstone.motionCursor<m_redstone.motions.size() && work){--work;++m_redstone.motionCursor;}
        if(m_redstone.motionCursor<m_redstone.motions.size())return false;
        m_redstone.motionCursor=0;m_redstone.phase=RedstoneWorldState::Phase::Commit;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Commit) {
        FlagScope publishing(m_redstone.publishing),transaction(m_blockTransaction),paired(m_pairMutation),commit(m_pistonCommit);
        if(!scan(m_redstone.staged,m_redstone.cursor,[&](const auto& entry){setBlock(entry.first.x,entry.first.y,entry.first.z,entry.second);}))return false;
        m_redstone.staged.clear();m_redstone.phase=RedstoneWorldState::Phase::Effects;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Effects) {
        FlagScope publishing(m_redstone.publishing),paired(m_pairMutation);
        while(m_redstone.effectCursor<m_pendingBlockChanges.size() && work) {
            --work;const auto change=m_pendingBlockChanges[m_redstone.effectCursor++];
            finishBlockChange(change.position,change.previous,change.current,change.record,change.revision);
        }
        if(m_redstone.effectCursor<m_pendingBlockChanges.size())return false;
        m_redstone.effectCursor=0;m_pendingBlockChanges.clear();m_redstone.dirty=false;
        m_redstone.dirtyDust.clear();
        m_redstone.phase=RedstoneWorldState::Phase::Drive;
        if(budget.expired())return false;
    }
    FlagScope committing(m_redstone.committingConsumers);
    if(m_redstone.phase==RedstoneWorldState::Phase::Drive) {
        while(m_redstone.driveCursor<m_redstone.readyConsumers.size() && work) {
            --work;const auto p=m_redstone.readyConsumers[m_redstone.driveCursor++];
            const auto loaded=getLoadedBlock(p.x,p.y,p.z);if(!loaded)continue;
            DoorState door;if(decodeDoor(*loaded,door)){refreshDoorPower(Redstone::vector(p));continue;}
            bool known=true;
            if(*loaded==BlockId::TNT && redstoneReceived(Redstone::vector(p),false,known) && known) {
                setBlock(p.x,p.y,p.z,BlockId::AIR);m_redstone.ignitions.push_back(Redstone::vector(p));
            }
        }
        if(m_redstone.driveCursor<m_redstone.readyConsumers.size())return false;
        m_redstone.driveCursor=0;m_redstone.readyConsumers.clear();
        // Consume the door quota once even when piston work spans several frames.
        std::vector<glm::ivec3> ready;
        size_t examined=0;
        for(auto it=m_pendingDoorPower.begin();it!=m_pendingDoorPower.end() && examined++<Config::BUTTON_TRANSITIONS_PER_TICK;) {
            const auto [x,y,z]=*it;
            if(generatedAt(x,z)) {ready.emplace_back(x,y,z);it=m_pendingDoorPower.erase(it);}
            else ++it;
        }
        for(const auto& p:ready)refreshDoorPower(p);
        m_redstone.phase=RedstoneWorldState::Phase::Pistons;
        if(budget.expired())return false;
    }
    if(!tickPistons(work))return false;
    m_redstone.committedBefore.clear();m_redstone.motionView.clear();
    m_redstone.phase=RedstoneWorldState::Phase::Ready;
    return true;
}


bool WorldBlocks::pistonReserved(const glm::ivec3& p) const {
    return m_redstone.reservations.count(Redstone::position(p))!=0;
}
bool WorldBlocks::chunkPinned(int cx,int cz) const {
    if(m_redstone.phase!=RedstoneWorldState::Phase::Ready)return true;
    if(m_replicaMode)for(const auto& motion:m_redstone.motions)for(const auto& edit:motion.edits())
        if(worldToChunkX(edit.first.x)==cx && worldToChunkZ(edit.first.z)==cz)return true;
    for(auto it=m_redstone.reservations.lower_bound({cx*16,Config::WORLD_MIN_Y,INT_MIN});it!=m_redstone.reservations.end() && it->first.x<(cx+1)*16;++it)
        if(worldToChunkZ(it->first.z)==cz)return true;
    return false;
}
bool WorldBlocks::applyExplosion(const std::vector<glm::ivec3>& positions) {
    auto batch = beginBlockEditBatch(BlockEditMode::Explosion);
    for (const auto& p : positions) batch.setBlock(p, BlockId::AIR);
    return batch.commit();
}

bool WorldBlocks::BlockEditBatch::commit() {
    if ((world.redstoneTickPending() && !world.m_runningInteractive) || world.m_replicaMode) return false;
    if(mode==BlockEditMode::Normal && edits.size()>1)return false;
    if(mode==BlockEditMode::Bulk && edits.size()>Config::BULK_EDIT_SLICE)return false;
    std::vector<Position> partners;
    for (const auto& [p,id]:edits) {
        if(!dimensionRules(world.dimension()).contains(p.y) ||
           (mode==BlockEditMode::Explosion && id!=BlockId::AIR))return false;
        const auto old=world.getLoadedBlock(p.x,p.y,p.z);
        if (!isValidBlockId(id) || !old || world.pistonReserved(Redstone::vector(p))) return false;
        if (*old==id) continue;
        if(Redstone::native(*old)) {
            const auto base=Redstone::blockState(*old);
            const auto slot=Redstone::nativeSlot(*old);
            if(base && base->kind==Kind::Piston && base->power) {
                const auto head=p+Redstone::offset(base->facing);
                if(edits.contains(head))continue;
                const auto cell=world.getLoadedBlock(head.x,head.y,head.z);
                if(!cell || world.pistonReserved(Redstone::vector(head)))return false;
                if(Redstone::native(*cell) && Redstone::pistonHead(Redstone::nativeSlot(*cell)))
                    partners.push_back(head);
            } else if(Redstone::pistonHead(slot)) {
                const auto face=static_cast<Face>((unsigned(slot)-unsigned(Redstone::NativeBlock::PISTON_HEAD_FIRST))%6);
                const auto other=p+Redstone::offset(Redstone::opposite(face));
                if(edits.contains(other))continue;
                const auto cell=world.getLoadedBlock(other.x,other.y,other.z);
                if(!cell || world.pistonReserved(Redstone::vector(other)))return false;
                const auto piston=Redstone::blockState(*cell);
                if(piston && piston->kind==Kind::Piston && piston->power && piston->facing==face)
                    partners.push_back(other);
            }
        }
        BedPart part;
        BedDirection direction;
        const bool bed=decodeBed(*old,part,direction);
        if (bed || *old==BlockId::SUNFLOWER_TOP || *old==BlockId::SUNFLOWER_BOTTOM) {
            const bool bottom=*old==BlockId::SUNFLOWER_BOTTOM;
            const auto offset=bed?bedPartnerOffset(*old):glm::ivec3(0,bottom?1:-1,0);
            const auto other=Redstone::position(Redstone::vector(p)+offset);
            if(edits.contains(other))continue;
            const auto cell=world.getLoadedBlock(other.x,other.y,other.z);
            if(!cell)return false;
            const auto expected=bed?bedBlock(part==BedPart::Foot?BedPart::Head:BedPart::Foot,direction):
                (bottom?BlockId::SUNFLOWER_TOP:BlockId::SUNFLOWER_BOTTOM);
            if(*cell==expected) {
                if(world.pistonReserved(Redstone::vector(other)))return false;
                partners.push_back(other);
            }
            continue;
        }
        DoorState door;
        if (decodeDoor(*old,door)) {
            DoorState replacement;
            if (decodeDoor(id,replacement) && sameDoorFamily(door,replacement) &&
                door.upper==replacement.upper) continue;
            const Position other{p.x,p.y+(door.upper?-1:1),p.z};
            if (edits.contains(other)) continue;
            const auto cell=world.getLoadedBlock(other.x,other.y,other.z);
            DoorState partner;
            if (cell && decodeDoor(*cell,partner) && sameDoorFamily(door,partner) &&
                door.upper!=partner.upper) {
                if (world.pistonReserved(Redstone::vector(other))) return false;
                partners.push_back(other);
            }
        }
    }
    for (auto partner:partners) edits.emplace(partner,BlockId::AIR);
    if (!edits.empty()) world.applyBlockTransaction(edits,mode);
    edits.clear();
    return true;
}

void WorldBlocks::applyBlockTransaction(const std::map<Position,BlockId>& edits,BlockEditMode mode) {
    if(mode==BlockEditMode::Normal && edits.size()==1) {
        const auto& [p,id]=*edits.begin();
        setBlock(p.x,p.y,p.z,id);
        return;
    }
    if(m_blockTransaction)throw std::logic_error("Nested block transaction");
    for(const auto& edit:edits)if(!getLoadedBlock(edit.first.x,edit.first.y,edit.first.z))
        throw std::logic_error("Unavailable block transaction target");
    FlagScope commit(m_pistonCommit);
    // A callback may open a second batch while a sliced circuit is still
    // publishing its effects. Keep the outer cursor and change list intact.
    auto outer=std::exchange(m_pendingBlockChanges,{});
    {
        FlagScope transaction(m_blockTransaction),paired(m_pairMutation);
        for(const auto& edit:edits)setBlock(edit.first.x,edit.first.y,edit.first.z,edit.second);
    }
    // Raw writes precede all callbacks, support, fluid, light and signal work.
    // Worker mesh snapshots cannot be submitted until this main-thread call ends.
    auto pending=std::exchange(m_pendingBlockChanges,std::move(outer));
    m_naturalStats.batchWrites+=edits.size();
    m_naturalStats.batchChanges+=pending.size();
    if(pending.empty())return;
    if(!m_fluidBatchActive && !m_redstone.publishing) {
        std::vector<glm::ivec3> positions;
        positions.reserve(pending.size());
        for(const auto& change:pending)positions.push_back(change.position);
        m_lighting.updateLightingBatch(positions);
    }
    {
        FlagScope paired(m_pairMutation);
        for(const auto& change:pending)finishBlockChange(change.position,change.previous,change.current,change.record,change.revision);
    }
    // Keep the membership set alive across the entire batch. Observer
    // transitions have already been published by finishBlockChange.
    {
        FlagScope collecting(m_draining);
        for (const auto& change:pending) {
            // This queue only checks support. Ordinary stone and air cannot
            // lose support. Keep unknown boundaries for deferred validation.
            for (int side=-1;side<6;++side) {
                const auto target=side<0?change.position:change.position+faceOffset(static_cast<FaceDir>(side));
                const auto key=Redstone::position(target);
                const auto cell=edits.find(key);
                const auto block=cell==edits.end() ? getLoadedBlock(key.x,key.y,key.z)
                                                   : std::optional<BlockId>(cell->second);
                if (block==BlockId::STONE || block==BlockId::AIR) {
                    ++m_naturalStats.batchSkipped;
                    continue;
                }
                if (m_notified.insert(key).second)
                    m_neighbors.push_back({change.position,target,change.previous,change.current,side});
            }
        }
    }
    drainNeighbors();
    std::set<std::pair<int,int>> chunks;
    for(const auto& edit:edits) {
        const int cx=worldToChunkX(edit.first.x),cz=worldToChunkZ(edit.first.z);
        chunks.emplace(cx,cz);
        const int x=edit.first.x-cx*16,z=edit.first.z-cz*16;
        if(!m_redstone.publishing && (x==0 || x==15) && (z==0 || z==15))
            m_redstone.atomicMeshes.emplace(cx+(x==0?-1:1),cz+(z==0?-1:1));
    }
    if(!m_redstone.publishing)m_redstone.transactions.push_back(std::move(chunks));
}
namespace {
Redstone::PushReaction pistonReaction(BlockId id) {
    using Reaction=Redstone::PushReaction;
    if(isFluid(id) || id==BlockId::FIRE || id==BlockId::SNOW_LAYER)return Reaction::Destroy;
    if(id==BlockId::CRYING_OBSIDIAN || respawnAnchorCharge(id)>=0)return Reaction::Block;
    if(const auto state=Redstone::blockState(id);state && Redstone::thin(state->kind))return Reaction::Destroy;
    if(id==BlockId::BEDROCK || id==BlockId::OBSIDIAN || NetherPortal::isPortal(id) ||
       id==BlockId::CRAFTING_TABLE || workstationTypeForBlock(id) || blockEntityTypeForBlock(id)) {
        // Circuit blocks have timing state too; only an unextended piston and
        // redstone block may move. Thin attached circuits break at the endpoint.
        const auto state=Redstone::blockState(id);
        if(!state)return Reaction::Block;
        if(Redstone::thin(state->kind))return Reaction::Destroy;
        if(state->kind==Kind::Piston)return state->power?Reaction::Block:Reaction::Move;
        return state->kind==Kind::Block || state->kind==Kind::Lamp || state->kind==Kind::Observer?Reaction::Move:Reaction::Block;
    }
    if(Redstone::native(id) && Redstone::pistonHead(Redstone::nativeSlot(id)))return Reaction::Block;
    ButtonState button;DoorState door;
    if(isTorch(id)||decodeButton(id,button)||decodeDoor(id,door)||isBed(id)||(getBlockProps(id).shape==RenderShape::Cross || getBlockProps(id).shape==RenderShape::CeilingCross || getBlockProps(id).shape==RenderShape::Spike))return Reaction::Destroy;
    return Reaction::Move;
}
}
bool WorldBlocks::startPiston(Position p,bool extending) {
    if(pistonReserved(Redstone::vector(p)) || m_redstone.motions.size()>=4096)return false;
    const auto id=getLoadedBlock(p.x,p.y,p.z);const auto state=id?Redstone::blockState(*id):std::nullopt;
    if(!state || state->kind!=Kind::Piston)return false;
    if(m_redstone.nextMotion==std::numeric_limits<uint64_t>::max())throw std::overflow_error("Piston transaction identity exhausted");
    Redstone::PistonMotion motion;motion.id=++m_redstone.nextMotion;motion.base=p;motion.piston=*state;motion.extending=extending;
    const auto query=[&](Position q)->std::optional<Redstone::PushCell> {
        if(!dimensionRules(dimension()).contains(q.y)||pistonReserved(Redstone::vector(q)))return {};
        const auto block=getLoadedBlock(q.x,q.y,q.z);if(!block)return {};
        const auto* entity=static_cast<const WorldBlocks*>(this)->getBlockEntity(Redstone::vector(q));
        const auto reaction=entity && entity->type!=BlockEntityType::Redstone?Redstone::PushReaction::Block:pistonReaction(*block);
        return Redstone::PushCell{static_cast<uint16_t>(*block),reaction};
    };
    if(extending) {
        const auto plan=Redstone::planPush(motion.head(),state->facing,query);if(!plan)return false;
        motion.moves=plan->moves;motion.destroyed=plan->destroy;
    } else {
        if(getLoadedBlock(motion.head().x,motion.head().y,motion.head().z)!=motion.headBlock())return false;
        const auto target=motion.head()+Redstone::offset(state->facing);
        if(state->alternate && dimensionRules(dimension()).contains(target.y)) {
            const auto cell=query(target);
            if(!cell)return false;
            if(cell->block && cell->reaction==Redstone::PushReaction::Move)
                motion.moves.push_back({target,motion.head(),cell->block});
        }
    }
    if(!Redstone::validMotion(motion))return false;
    ItemStack destroyed;
    if(motion.destroyed) {
        const auto destroyedPosition=Redstone::vector(*motion.destroyed);const auto destroyedId=getBlock(destroyedPosition.x,destroyedPosition.y,destroyedPosition.z);
        if(!isFluid(destroyedId) && destroyedId!=BlockId::FIRE)destroyed={itemForBlock(destroyedId),1,0};
        DoorState door;std::optional<glm::ivec3> partner;
        if(decodeDoor(destroyedId,door))partner=destroyedPosition+glm::ivec3(0,door.upper?-1:1,0);
        else if(isBed(destroyedId))partner=destroyedPosition+bedPartnerOffset(destroyedId);
        else if(destroyedId==BlockId::SUNFLOWER_BOTTOM || destroyedId==BlockId::SUNFLOWER_TOP)partner=destroyedPosition+glm::ivec3(0,destroyedId==BlockId::SUNFLOWER_TOP?-1:1,0);
        if(partner) {
            const auto other=getLoadedBlock(partner->x,partner->y,partner->z);if(!other)return false;
            if(*other!=BlockId::AIR)motion.additionalDestroy.push_back(Redstone::position(*partner));
        }
    }
    if(!Redstone::validMotion(motion))return false;
    for(auto& move:motion.moves)move.persistentLeaf=m_persistence.persistentLeaf(Redstone::vector(move.from));
    m_redstone.motions.push_back(motion);
    for(const auto& edit:motion.edits())m_redstone.reservations.emplace(edit.first,motion.id);
    // Write ahead of the first voxel change. A partially flushed cross-chunk
    // save is repaired by the same journal overlay in every chunk load path.
    if(m_saveStore)m_saveStore->savePistonMotion(motion);
    applyBlockTransaction(motion.edits(),BlockEditMode::Atomic);
    if(!destroyed.empty() && gameRules().boolean(GameRuleId::BlockDrops))m_supportDrops.push_back({Redstone::vector(*motion.destroyed),destroyed});
    m_interactionSounds.push_back({Redstone::vector(p),false,extending,false,static_cast<uint8_t>(extending?5:6)});
    return true;
}
bool WorldBlocks::tickPistons(size_t& work) {
    while(m_redstone.motionRemaining && work) {
        --work;--m_redstone.motionRemaining;
        auto& index=m_redstone.motionCursor;
        auto& motion=m_redstone.motions[index];bool loaded=true;
        for(const auto& edit:motion.edits())if(!getLoadedBlock(edit.first.x,edit.first.y,edit.first.z))loaded=false;
        if(!loaded){++index;continue;}
        if(motion.age<2) {
            const auto direction=glm::dvec3(Redstone::vector(Redstone::offset(motion.extending?motion.piston.facing:Redstone::opposite(motion.piston.facing))));
            const double progress=motion.age*.5;
            const auto sweep=[&](Position from,BlockId block) {
                const auto boxes=blockCollisionBoxes(block);
                for(unsigned i=0;i<boxes.count;++i) {
                    const auto minimum=glm::dvec3(Redstone::vector(from))+direction*progress+glm::dvec3(boxes.boxes[i].min);
                    const auto maximum=glm::dvec3(Redstone::vector(from))+direction*progress+glm::dvec3(boxes.boxes[i].max);
                    m_redstone.sweeps.push_back({minimum,maximum,direction*.5});
                }
            };
            for(const auto& move:motion.moves)sweep(move.from,static_cast<BlockId>(move.block));
            sweep(motion.extending?motion.base:motion.head(),motion.headBlock());
            ++motion.age;
            if(m_saveStore)m_saveStore->savePistonMotion(motion);
        }
        if(motion.age==2) {
            const auto edits=motion.edits();applyBlockTransaction(edits,BlockEditMode::Atomic);
            for(const auto& move:motion.moves)
                if(move.persistentLeaf)m_persistence.protectLeaf(Redstone::vector(move.to));
            if(m_saveStore) {
                std::set<std::pair<int,int>> chunks;
                for(const auto& edit:edits)chunks.emplace(worldToChunkX(edit.first.x),worldToChunkZ(edit.first.z));
                m_chunks.withUnique([&](ChunkStore&){for(const auto& key:chunks){m_persistence.saveOverrides(key.first,key.second);m_persistence.saveBlockEntities(key.first,key.second);}});
            }
            const auto completedId=motion.id;
            for(const auto& edit:edits) {
                m_redstone.reservations.erase(edit.first);
                m_redstone.enqueue(edit.first);
                m_fluids.scheduleAround(Redstone::vector(edit.first));
            }
            m_redstone.motions.erase(m_redstone.motions.begin()+static_cast<std::ptrdiff_t>(index));
            if(m_saveStore)m_saveStore->erasePistonMotion(completedId);
        } else ++index;
    }
    if(m_redstone.motionRemaining)return false;
    m_redstone.motionCursor=0;
    while(m_redstone.requestCursor<m_redstone.pistonRequests.size() && work) {
        --work;
        const auto request=m_redstone.pistonRequests[m_redstone.requestCursor++];
        // A blocked push can depend on an obstruction twelve blocks away,
        // a reserved cell or a chunk outside the signal neighborhood.
        if(!startPiston(request.first,request.second))m_redstone.enqueue(request.first);
    }
    if(m_redstone.requestCursor<m_redstone.pistonRequests.size())return false;
    m_redstone.requestCursor=0;m_redstone.pistonRequests.clear();return true;
}

std::vector<BlockCollisionBox> WorldBlocks::collisionBoxesAt(const glm::ivec3& p) const {
    const auto fixed=blockCollisionBoxes(getBlock(p.x,p.y,p.z));
    std::vector<BlockCollisionBox> result(fixed.boxes.begin(),fixed.boxes.begin()+fixed.count);
    for(const auto& motion:pistonMotions()) {
        const auto direction=glm::dvec3(Redstone::vector(Redstone::offset(motion.extending?motion.piston.facing:Redstone::opposite(motion.piston.facing))));
        const auto add=[&](Position from,BlockId block) {
            const auto offset=glm::dvec3(Redstone::vector(from)-p)+direction*(motion.age*.5);
            const auto boxes=blockCollisionBoxes(block);
            for(unsigned i=0;i<boxes.count;++i) {
                const auto minimum=offset+glm::dvec3(boxes.boxes[i].min),maximum=offset+glm::dvec3(boxes.boxes[i].max);
                if(glm::any(glm::lessThanEqual(maximum,glm::dvec3(0))) || glm::any(glm::greaterThanEqual(minimum,glm::dvec3(1))))continue;
                result.push_back({glm::vec3(glm::max(minimum,glm::dvec3(0))),glm::vec3(glm::min(maximum,glm::dvec3(1)))});
            }
        };
        for(const auto& move:motion.moves)add(move.from,static_cast<BlockId>(move.block));
        add(motion.extending?motion.base:motion.head(),motion.headBlock());
    }
    return result;
}

void WorldBlocks::retireRedstoneChunkUnlocked(int cx,int cz,bool keepWarm) {
    m_redstone.atomicMeshes.erase({cx,cz});
    for(auto it=m_redstone.containerSignals.lower_bound({cx*16,Config::WORLD_MIN_Y,INT_MIN});it!=m_redstone.containerSignals.end() && it->first.x<(cx+1)*16;) {
        if(worldToChunkZ(it->first.z)==cz)it=m_redstone.containerSignals.erase(it);else ++it;
    }
    const auto found=m_redstone.components.find({cx,cz});if(found==m_redstone.components.end())return;
    for(const auto p:found->second) {
        const auto it=m_redstone.nodes.find(p);
        if(it!=m_redstone.nodes.end()) {
            auto& node=it->second;
            if(!node.blocked && node.active) {
                node.suspended=m_scheduler.eventsFor(p,node.identity);
                m_scheduler.cancel(p,node.identity);
            }
            if(keepWarm)m_redstone.pendingLifecycle.insert(p);
            else m_redstone.forgetComponent(p);
            node.active=false;
            Redstone::CircuitSnapshot snapshot;snapshot.burnout=node.device.burnout();snapshot.observerPending=node.device.observerPending();
            for(const auto& event:node.suspended)snapshot.events.push_back({event.event.kind,static_cast<uint16_t>(event.remaining),event.event.value,event.event.sequence});
            m_persistence.setCircuitStateUnlocked(Redstone::vector(p),Redstone::encodeSnapshot(snapshot));
            if(!keepWarm)m_redstone.nodes.erase(it);
        }
        if(!keepWarm){m_redstone.consumerChecks.erase(p);m_redstone.consumers.erase(p);m_redstone.frozenDust.erase(p);m_redstone.observations.erase(p);}
    }
    if(!keepWarm)m_redstone.components.erase(found);
}
