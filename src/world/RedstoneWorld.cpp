#include "world/EditScope.h"
#include "world/Chunk.h"
#include "world/ChunkStore.h"
#include "world/WorldPersistence.h"
#include "world/BlockMutationService.h"
#include "world/WorldSimulation.h"
#include "world/FluidScheduler.h"
#include "world/RedstoneSystem.h"
#include "game/DimensionRules.h"
#include "world/BlockStorage.h"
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

using ChunkCoordinates::worldToChunkX;
using ChunkCoordinates::worldToChunkZ;

namespace {
bool observableChange(BlockId previous,BlockId current) {
    const auto old=Redstone::blockState(previous),next=Redstone::blockState(current);
    if(old && next && old->kind==Kind::Repeater && next->kind==Kind::Repeater) {
        auto a=*old,b=*next;a.locked=b.locked=false;
        return Redstone::encode(a)!=Redstone::encode(b);
    }
    return previous!=current;
}

}

void RedstoneSystem::registerRedstone(const glm::ivec3& p,BlockId id,bool notifyObservers,const std::vector<uint8_t>* saved) {
    const auto key=Redstone::position(p);
    if(!m_redstone.publishing) {
        const auto existing=m_redstone.nodes.find(key);
        if(existing!=m_redstone.nodes.end()) {
            m_timeline.events().cancel(key,existing->second.identity);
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
    if(decodeDoor(id,door, world.registry())||id==BlockId::TNT) {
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
void RedstoneSystem::notifyRedstoneObservers(Position key) {
    for(uint8_t face=0;face<6;++face) {
        const auto neighbor=key+Redstone::offset(static_cast<Face>(face));
        const auto found=m_redstone.nodes.find(neighbor);
        if(found==m_redstone.nodes.end())continue;
        if(!world.getLoadedBlock(neighbor.x,neighbor.y,neighbor.z))continue;
        auto& node=found->second;const auto state=node.device.state();
        if(!node.active && std::none_of(world.getSimulationChunks().begin(),world.getSimulationChunks().end(),[&](const Chunk* chunk){return chunk->cx==worldToChunkX(neighbor.x) && chunk->cz==worldToChunkZ(neighbor.z);}))continue;
        if(state.kind==Kind::Observer && neighbor+Redstone::offset(Redstone::opposite(state.facing))==key) {
            m_redstone.checks.insert(neighbor);
            node.device.input({0,0,false,true},neighbor,node.identity,m_timeline.events());
            if(node.blocked) {
                const auto pending=m_timeline.events().eventsFor(neighbor,node.identity);
                m_timeline.events().cancel(neighbor,node.identity);
                for(const auto& event:pending)if(std::none_of(node.suspended.begin(),node.suspended.end(),[&](const auto& saved){return saved.event.kind==event.event.kind;}))node.suspended.push_back(event);
            }
            Redstone::CircuitSnapshot snapshot;snapshot.observerPending=node.device.observerPending();
            const auto events=node.active && !node.blocked?m_timeline.events().eventsFor(neighbor,node.identity):node.suspended;
            for(const auto& event:events)snapshot.events.push_back({event.event.kind,static_cast<uint16_t>(event.remaining),event.event.value,event.event.sequence});
            m_persistence.setCircuitState(Redstone::vector(neighbor),Redstone::encodeSnapshot(snapshot));
        }
    }
}
void RedstoneSystem::redstoneChanged(const glm::ivec3& p,BlockId previous,BlockId current) {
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
        const auto block=world.getLoadedBlock(q.x,q.y,q.z);if(!block)continue;
        DoorState door;if(decodeDoor(*block,door, world.registry())||*block==BlockId::TNT) {
            const auto recipient=Redstone::position(q);
            if(m_redstone.consumers.insert(recipient).second)
                m_redstone.consumerChecks.insert(recipient);
            m_redstone.components[{worldToChunkX(q.x),worldToChunkZ(q.z)}].insert(recipient);
        }
    }
}

uint8_t RedstoneSystem::redstoneOutput(const glm::ivec3& p,Face face,bool wire,bool& known) const {
    if(!dimensionRules(world.dimension()).contains(p.y))return 0;
    const auto loaded=world.getLoadedBlock(p.x,p.y,p.z);
    if(!loaded){known=false;return 0;}
    ButtonState button;
    if(decodeButton(*loaded,button, world.registry()))return button.pressed?15:0;
    auto state=Redstone::blockState(*loaded);
    const auto live=m_redstone.nodes.find(Redstone::position(p));
    if(m_redstone.evaluating && live!=m_redstone.nodes.end())state=live->second.device.state();
    if(!state)return 0;
    if(state->kind==Kind::Dust) {
        if(wire || face==Face::Up || (state->alternate && face!=Face::Down))return 0;
        if(m_redstone.frozenDust.count(Redstone::position(p)))known=false;
        if(face!=Face::Down) {
            const auto shape=Redstone::connections(Redstone::position(p),state->alternate,world.registry(),[&](Position q){
                const auto id=world.getLoadedBlock(q.x,q.y,q.z);
                if(!id && dimensionRules(world.dimension()).contains(q.y))known=false;
                return id.value_or(BlockId::AIR);
            });
            if(!(shape.mask&(1u<<(unsigned(face)-2))))return 0;
        }
        return state->power;
    }
    return Redstone::output(*state,face,Redstone::opposite(state->facing)).weak;
}
uint8_t RedstoneSystem::redstoneConducted(const glm::ivec3& p,bool strongOnly,bool& known) const {
    const auto conductor=world.getLoadedBlock(p.x,p.y,p.z);
    if(!conductor){if(dimensionRules(world.dimension()).contains(p.y))known=false;return 0;}
    if(!Redstone::conductive(*conductor, world.registry()))return 0;
    uint8_t power=0;
    for(uint8_t raw=0;raw<6;++raw) {
        const auto direction=static_cast<Face>(raw);
        const auto source=p+Redstone::vector(Redstone::offset(direction));
        const auto input=world.getLoadedBlock(source.x,source.y,source.z);
        if(!input){if(dimensionRules(world.dimension()).contains(source.y))known=false;continue;}
        ButtonState button;
        if(decodeButton(*input,button, world.registry())) {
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
uint8_t RedstoneSystem::redstoneReceived(const glm::ivec3& p,bool wire,bool& known) const {
    uint8_t power=0;
    const auto receiver=Redstone::blockState(world.getBlock(p.x,p.y,p.z));
    for(uint8_t raw=0;raw<6;++raw) {
        const auto direction=static_cast<Face>(raw);
        if(receiver && receiver->kind==Kind::Piston && direction==receiver->facing)continue;
        const auto q=p+Redstone::vector(Redstone::offset(direction));
        power=std::max(power,redstoneOutput(q,Redstone::opposite(direction),wire,known));
        const auto cell=world.getLoadedBlock(q.x,q.y,q.z);
        if(cell && Redstone::conductive(*cell, world.registry()))power=std::max(power,redstoneConducted(q,wire,known));
    }
    return power;
}

void RedstoneSystem::publishRedstone(Position p,const Redstone::State& state) {
    const auto id=Redstone::block(state);
    const auto previous=world.getLoadedBlock(p.x,p.y,p.z);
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

bool RedstoneSystem::settle(size_t& work) {
    const auto scan=[&](auto& entries,std::optional<Position>& cursor,const auto& visit) {
        auto it=cursor?entries.upper_bound(*cursor):entries.begin();
        while(it!=entries.end() && work) {
            --work;const auto key=it->first;cursor=key;visit(*it);it=entries.upper_bound(key);
        }
        if(it!=entries.end())return false;
        cursor.reset();return true;
    };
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
                    const auto above=world.getLoadedBlock(p.x,p.y+1,p.z),beside=world.getLoadedBlock(q.x,q.y,q.z);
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
        m_executor.run(shapes.size(),64,[&](size_t i) {
            const auto& shape=shapes[i];
            for(uint8_t side=2;side<6;++side) {
                const auto& edge=shape.sides[side-2];
                if(!edge.candidates)continue;
                const auto q=shape.p+Redstone::offset(static_cast<Face>(side));
                if((edge.candidates&1) && !blockCollisionBoxes(edge.beside, world.registry()).count)
                    edges[i].push_back(q+Position{0,-1,0});
                if(edge.candidates&2)edges[i].push_back(q);
                if((edge.candidates&4) && !isFullCollisionBlock(edge.above, world.registry()) &&
                   blockSupportsFace(edge.beside,FaceDir::TOP, world.registry()))edges[i].push_back(q+Position{0,1,0});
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
}

bool RedstoneSystem::advance(RedstoneWorkBudget budget) {
    FlagScope evaluating(m_redstone.evaluating);
    size_t work=budget.propagation;
    const auto& active=m_timeline.window();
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
                    m_timeline.events().resume(node.suspended);
                    node.suspended.clear();
                } else {
                    node.suspended=m_timeline.events().eventsFor(p,node.identity);
                    m_timeline.events().cancel(p,node.identity);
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
                const auto behind=world.getLoadedBlock(rear.x,rear.y,rear.z);
                if(behind && Redstone::conductive(*behind, world.registry()))inputs.rear=std::max(inputs.rear,redstoneConducted(rear,false,known));
                for(uint8_t side=2;side<6;++side) {
                    const auto face=static_cast<Face>(side);if(face==state.facing || face==Redstone::opposite(state.facing))continue;
                    const auto q=p+Redstone::vector(Redstone::offset(face));
                    const auto strength=redstoneOutput(q,Redstone::opposite(face),false,known);
                    const auto source=world.getLoadedBlock(q.x,q.y,q.z);const auto diode=source?Redstone::blockState(*source):std::nullopt;
                    if(diode && (diode->kind==Kind::Dust || diode->kind==Kind::Repeater || diode->kind==Kind::Comparator || diode->kind==Kind::Block))
                        inputs.side=std::max(inputs.side,strength);
                    if(diode && (diode->kind==Kind::Repeater || diode->kind==Kind::Comparator) && strength)inputs.locked=true;
                }
                if(state.kind==Kind::Comparator) {
                    auto containerPosition=rear;
                    auto container=std::as_const(m_persistence).getBlockEntity(rear);
                    if(!container && behind && Redstone::conductive(*behind, world.registry()) && inputs.rear<15) {
                        const auto farther=rear-Redstone::vector(Redstone::offset(state.facing));
                        if(!world.getLoadedBlock(farther.x,farther.y,farther.z) && dimensionRules(world.dimension()).contains(farther.y))known=false;
                        else {containerPosition=farther;container=std::as_const(m_persistence).getBlockEntity(farther);}
                    }
                    if(container && (container->type==BlockEntityType::Chest || container->type==BlockEntityType::Furnace || container->type==BlockEntityType::BrewingStand)) {
                        const auto key=Redstone::position(containerPosition);
                        auto cached=m_redstone.containerSignals.find(key);
                        if(cached==m_redstone.containerSignals.end()) {
                            std::vector<Redstone::Slot> slots;
                            for(int i=0;i<containerStackCount(container->type);++i) {const auto* stack=containerStack(*container,i);slots.push_back({stack->count,stack->empty()?uint8_t(64):getItemProps(stack->id, world.registry()).maxStack});}
                            cached=m_redstone.containerSignals.emplace(key,Redstone::fullness(slots)).first;
                        }
                        inputs.rear=cached->second;
                    }
                }
            } else if(state.kind==Kind::Lamp || state.kind==Kind::Piston)inputs.rear=redstoneReceived(p,false,known);
            else if(state.kind==Kind::Observer) {
                const auto front=p-Redstone::vector(Redstone::offset(state.facing));
                known=!dimensionRules(world.dimension()).contains(front.y)||world.getLoadedBlock(front.x,front.y,front.z).has_value();
            }
            else {if(age && !node.blocked)node.device.activeTick();return;}
            if(!known && !node.blocked) {
                node.suspended=m_timeline.events().eventsFor(entry.first,node.identity);m_timeline.events().cancel(entry.first,node.identity);node.blocked=true;
            } else if(known && node.blocked) {
                m_timeline.events().resume(node.suspended);node.suspended.clear();node.blocked=false;
            }
            if(known && node.device.input(inputs,entry.first,node.identity,m_timeline.events()) && state.kind!=Kind::Lamp)
                publishRedstone(entry.first,node.device.state());
            if(age && !node.blocked)node.device.activeTick();
        });
    };
    if(m_redstone.phase==RedstoneWorldState::Phase::Inputs) {
        if(!settle(work))return false;
        m_redstone.phase=RedstoneWorldState::Phase::InputSample;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::InputSample) {
        if(!sample(true))return false;
        m_redstone.phase=RedstoneWorldState::Phase::Events;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Events) {
        if(!m_timeline.events().advance(budget.events,[&](Position p,uint64_t identity) {
            const auto node=m_redstone.nodes.find(p);
            return node!=m_redstone.nodes.end() && node->second.identity==identity;
        },[&](const Redstone::Event& event) {
            auto& node=m_redstone.nodes.at(event.position);
            m_redstone.checks.insert(event.position);
            using Result=Redstone::TransitionGuard::Result;
            const auto result=m_redstone.transitions.advance(node.device,event,m_timeline.events(),
                [](auto& device,const auto& e,auto& queue){device.apply(e,queue);});
            if(result==Result::Cycle) {
                if (m_cycleWarning) m_cycleWarning(m_timeline.events().tick(),
                    {event.position.x, event.position.y, event.position.z});
            }
            if(result==Result::Publish && node.device.state().kind!=Kind::Lamp)
                publishRedstone(event.position,node.device.state());
        }))return false;
        m_redstone.phase=RedstoneWorldState::Phase::Outputs;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Outputs) {
        if(!settle(work))return false;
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
            if(state.kind==Kind::Piston && !pistons.pistonReserved(Redstone::vector(entry.first))) {
                bool known=true;const bool powered=redstoneReceived(Redstone::vector(entry.first),false,known)>0;
                if(known && powered!=(state.power!=0))pistons.request(entry.first,powered);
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
            const auto current=staged!=m_redstone.staged.end()?std::optional<BlockId>(staged->second):world.getLoadedBlock(entry.first.x,entry.first.y,entry.first.z);
            if(current && observableChange(entry.second,*current))notifyRedstoneObservers(entry.first);
        }))return false;
        m_redstone.observations.clear();m_redstone.phase=RedstoneWorldState::Phase::Snapshots;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Snapshots) {
        if(!scanDevices([&](const auto& entry) {
            const auto& node=entry.second;
            Redstone::CircuitSnapshot snapshot;snapshot.burnout=node.device.burnout();snapshot.observerPending=node.device.observerPending();
            const auto events=node.active && !node.blocked?m_timeline.events().eventsFor(entry.first,node.identity):node.suspended;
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
        if (!pistons.scan(work)) return false;
        m_redstone.phase=RedstoneWorldState::Phase::Commit;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Commit) {
        FlagScope publishing(m_redstone.publishing);
        if (!m_edit.stage([&] {
            return scan(m_redstone.staged,m_redstone.cursor,[&](const auto& entry) {
                world.setBlock(entry.first.x,entry.first.y,entry.first.z,entry.second);
            });
        })) return false;
        m_redstone.staged.clear();m_redstone.phase=RedstoneWorldState::Phase::Effects;
        if(budget.expired())return false;
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Effects) {
        FlagScope publishing(m_redstone.publishing);
        if (!m_edit.effects(m_redstone.effectCursor,work)) return false;
        m_redstone.dirty=false;
        m_redstone.dirtyDust.clear();
        m_redstone.phase=RedstoneWorldState::Phase::Drive;
        if(budget.expired())return false;
    }
    FlagScope committing(m_redstone.committingConsumers);
    if(m_redstone.phase==RedstoneWorldState::Phase::Drive) {
        while(m_redstone.driveCursor<m_redstone.readyConsumers.size() && work) {
            --work;const auto p=m_redstone.readyConsumers[m_redstone.driveCursor++];
            const auto loaded=world.getLoadedBlock(p.x,p.y,p.z);if(!loaded)continue;
            DoorState door;if(decodeDoor(*loaded,door, world.registry())){refreshDoorPower(Redstone::vector(p));continue;}
            bool known=true;
            if(*loaded==BlockId::TNT && redstoneReceived(Redstone::vector(p),false,known) && known) {
                world.setBlock(p.x,p.y,p.z,BlockId::AIR);m_redstone.ignitions.push_back(Redstone::vector(p));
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
    if (!pistons.advance(work,[&](Position p){ m_redstone.enqueue(p); })) return false;
    m_redstone.committedBefore.clear();pistons.finishTick();
    m_redstone.phase=RedstoneWorldState::Phase::Ready;
    return true;
}


void RedstoneSystem::retireRedstoneChunkUnlocked(int cx,int cz,bool keepWarm) {
    for(auto it=m_redstone.containerSignals.lower_bound({cx*16,Config::WORLD_MIN_Y,INT_MIN});it!=m_redstone.containerSignals.end() && it->first.x<(cx+1)*16;) {
        if(worldToChunkZ(it->first.z)==cz)it=m_redstone.containerSignals.erase(it);else ++it;
    }
    const auto found=m_redstone.components.find({cx,cz});if(found==m_redstone.components.end())return;
    for(const auto p:found->second) {
        const auto it=m_redstone.nodes.find(p);
        if(it!=m_redstone.nodes.end()) {
            auto& node=it->second;
            if(!node.blocked && node.active) {
                node.suspended=m_timeline.events().eventsFor(p,node.identity);
                m_timeline.events().cancel(p,node.identity);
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
