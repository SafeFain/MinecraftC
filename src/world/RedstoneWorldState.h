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
    std::set<Redstone::Position> devices, actuators;
    void forgetComponent(Redstone::Position p) {
        pendingLifecycle.erase(p);
        devices.erase(p);
        actuators.erase(p);
    }
    void rememberComponent(Redstone::Position p,Redstone::Kind kind) {
        using Kind=Redstone::Kind;
        pendingLifecycle.insert(p);
        if(kind==Kind::Dust || kind==Kind::Block || kind==Kind::Lever)return;
        devices.insert(p);
        if(kind==Kind::Lamp || kind==Kind::Piston)actuators.insert(p);
    }
    void activationChanged(std::pair<int,int> chunk) {
        const auto it=components.find(chunk);
        if(it!=components.end())pendingLifecycle.insert(it->second.begin(),it->second.end());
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
