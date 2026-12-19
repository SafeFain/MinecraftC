#pragma once
#include "world/RedstoneDevice.h"
#include "world/Block.h"
#include "Config.h"
#include "world/PistonMotion.h"
#include <memory>
#include <chrono>
#include <glm/glm.hpp>

struct RedstoneWorkBudget {
    // Per invocation: due events, and sparse scan/graph/frontier entries.
    size_t events=Config::REDSTONE_EVENTS_PER_TICK;
    size_t propagation=Config::REDSTONE_PROPAGATION_PER_TICK;
    std::chrono::steady_clock::time_point deadline=std::chrono::steady_clock::time_point::max();
    // Differential tests can force the original sampling domain for a tick.
    bool referenceScan=false;
    bool expired() const {
        return deadline!=std::chrono::steady_clock::time_point::max() &&
               std::chrono::steady_clock::now()>=deadline;
    }
};

struct RedstoneWorldState {
    enum class Phase { Ready, Lifecycle, Inputs, InputSample, Events, Outputs, OutputSample, Lamps, Consumers, Observations, Snapshots, Motions, Commit, Effects, Drive, Pistons };
    struct Node {
        uint64_t identity;
        Redstone::Device device;
        std::vector<BlockUpdateScheduler::Paused> suspended;
        bool active=false,blocked=false;
    };
    Redstone::TransitionGuard transitions;
    std::map<Redstone::Position,Node> nodes;
    std::set<Redstone::Position> consumers;
    std::map<std::pair<int,int>,std::set<Redstone::Position>> components;
    std::set<std::pair<int,int>> activeChunks;
    std::set<Redstone::Position> pendingLifecycle;
    std::set<Redstone::Position> devices;
    // The same ordered work set feeds both sampling passes. Events and dust
    // settling can add recipients before the second pass. Timers survive the
    // snapshot barrier, while an idle component leaves the queue.
    std::set<Redstone::Position> checks, nextChecks, consumerChecks;
    uint64_t deviceSamples=0,consumerVisits=0;
    void enqueue(Redstone::Position p) {
        if(devices.contains(p))checks.insert(p);
        if(consumers.contains(p))consumerChecks.insert(p);
    }
    void signalChanged(Redstone::Position p) {
        if(devices.empty() && consumers.empty())return;
        // One adjacent conductor can forward power. A second cannot.
        for(int x=-2;x<=2;++x)for(int y=-2;y<=2;++y) {
            const int remaining=2-std::abs(x)-std::abs(y);
            for(int z=-remaining;z<=remaining;++z)
                enqueue(p+Redstone::Position{x,y,z});
        }
    }
    void containerChanged(Redstone::Position p) {
        containerSignals.erase(p);
        if(devices.empty())return;
        for(uint8_t i=2;i<6;++i) {
            const auto face=static_cast<Redstone::Face>(i);
            auto q=p;
            for(int distance=1;distance<=2;++distance) {
                q=q+Redstone::offset(face);
                const auto it=nodes.find(q);
                if(it==nodes.end())continue;
                const auto& state=it->second.device.state();
                if(state.kind==Redstone::Kind::Comparator && state.facing==face)
                    (phase==Phase::Ready || phase>Phase::Snapshots?checks:nextChecks).insert(q);
            }
        }
    }
    void forgetComponent(Redstone::Position p) {
        pendingLifecycle.erase(p);
        devices.erase(p);
        checks.erase(p);
        nextChecks.erase(p);
    }
    void rememberComponent(Redstone::Position p,Redstone::Kind kind) {
        using Kind=Redstone::Kind;
        pendingLifecycle.insert(p);
        if(kind==Kind::Dust || kind==Kind::Block || kind==Kind::Lever)return;
        devices.insert(p);
        checks.insert(p);
    }
    void activationChanged(std::pair<int,int> chunk) {
        // A sample can cross the seam via a conductor and a shaped dust
        // connection. Include diagonal chunk corners as well.
        for(int x=-1;x<=1;++x)for(int z=-1;z<=1;++z) {
            const auto near=components.find({chunk.first+x,chunk.second+z});
            if(near==components.end())continue;
            for(const auto p:near->second) {
                const int dx=p.x-chunk.first*Config::CHUNK_SIZE_X;
                const int dz=p.z-chunk.second*Config::CHUNK_SIZE_Z;
                if(dx>=-4 && dx<Config::CHUNK_SIZE_X+4 && dz>=-4 && dz<Config::CHUNK_SIZE_Z+4)
                    pendingLifecycle.insert(p);
            }
        }
    }
    std::map<Redstone::Position,uint8_t> containerSignals;
    std::set<Redstone::Position> frozenDust,dirtyDust;
    bool fullGraph=true;
    uint64_t graphVisits=0,topologyHits=0,topologyBuilds=0;
    // Cache only verified directed edges. Signals and boundary uncertainty
    // always come from the current tick, never from the topology cache.
    std::map<Redstone::Position,std::vector<Redstone::Position>> topology;
    void invalidateTopology(Redstone::Position p) {
        if(topology.empty())return;
        for(int dx=-1;dx<=1;++dx)for(int dz=-1;dz<=1;++dz) {
            if(dx && dz)continue;
            for(int dy=-1;dy<=1;++dy)
                topology.erase(p+Redstone::Position{dx,dy,dz});
        }
    }
    void invalidateDust(Redstone::Position p) {
        dirty=true;
        propagation.reset();
        graph.reset();
        if (fullGraph) return;
        // A strong power source may reach dust through an adjacent conductor.
        for (int x=-2;x<=2;++x) for (int y=-2;y<=2;++y) for(int z=-2;z<=2;++z) {
            if (std::abs(x)+std::abs(y)+std::abs(z)>2) continue;
            const auto q=p+Redstone::Position{x,y,z};
            const auto it=nodes.find(q);
            if (it!=nodes.end() && it->second.device.state().kind==Redstone::Kind::Dust)
                dirtyDust.insert(q);
        }
    }
    std::map<Redstone::Position,BlockId> observations;
    struct GraphBuild {
        enum class Stage {Nodes, Boundary, Prune, Propagate, Publish};
        Stage stage=Stage::Nodes;
        std::map<Redstone::Position,Redstone::DustPropagation::Wire> wires;
        std::map<Redstone::Position,std::vector<Redstone::Position>> adjacency;
        std::set<Redstone::Position> uncertain,pending,frontier,visited;
        bool local=false;
        std::optional<Redstone::Position> cursor;
    };
    std::unique_ptr<GraphBuild> graph;
    std::unique_ptr<Redstone::DustPropagation> propagation;
    std::optional<Redstone::Position> cursor;
    std::map<Redstone::Position,BlockId> staged;
    bool evaluating=false;
    size_t motionCursor=0,driveCursor=0,effectCursor=0,motionRemaining=0,requestCursor=0;
    std::map<Redstone::Position,BlockId> committedBefore,externalEdits;
    std::vector<Redstone::PistonMotion> motionView;
    std::vector<Redstone::Position> readyConsumers;
    std::vector<std::pair<Redstone::Position,bool>> pistonRequests;
    std::vector<glm::ivec3> ignitions;
    std::vector<Redstone::PistonMotion> motions;
    std::map<Redstone::Position,uint64_t> reservations;
    std::vector<Redstone::PistonSweep> sweeps;
    uint64_t nextMotion=0;
    std::vector<std::set<std::pair<int,int>>> transactions;
    std::set<std::pair<int,int>> atomicMeshes;
    uint64_t replicaMotionTick=0;
    uint64_t nextIdentity=0;
    Phase phase=Phase::Ready;
    bool dirty=true,publishing=false,committingConsumers=false;
};
