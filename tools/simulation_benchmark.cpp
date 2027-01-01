#include "world/RedstoneScheduler.h"
#include "../tests/WorldRuntimeFixture.h"
#include "world/RedstoneBlocks.h"
#include "world/BulkBlockEdit.h"
#include "world/BiomeBlockLogic.h"
#include "entity/EntityManager.h"
#include "player/Player.h"
#include <memory>
#include <chrono>
#include <iostream>
#include <string_view>

using namespace Redstone;
namespace {
struct SimulationStateHasher {
    uint64_t hash=14695981039346656037ULL;
    void add(uint64_t v) {
        for(int i=0;i<8;++i) {
            hash=(hash^(v&255))*1099511628211ULL;
            v>>=8;
        }
    }
};
struct SimulationProfiler {
    using Clock=std::chrono::steady_clock;
    template<class Run>
    static void measure(std::string_view name,Run run) {
        const auto expected=run();
        std::array<double,5> times{};
        for (double& sample:times) {
            const auto start=Clock::now();
            const auto actual=run();
            sample=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            if (expected!=actual) throw std::logic_error("unstable benchmark result");
        }
        std::sort(times.begin(),times.end());
        std::cout<<name<<" median_ms="<<times[2]<<" hash="<<expected<<'\n';
    }
};

uint64_t wireReplay(int groups,int length,size_t budget) {
    std::map<Position,DustPropagation::Wire> wires;
    for (int z=0;z<groups;++z) for (int x=0;x<length;++x) {
        auto& wire=wires[{x,0,z*3}];
        if (x%32==0) wire.source=15;
        if (x>0) wire.neighbors.push_back({x-1,0,z*3});
        if (x+1<length) wire.neighbors.push_back({x+1,0,z*3});
    }
    DustPropagation work(std::move(wires));
    while (!work.step(budget)) {}
    SimulationStateHasher state;
    for (const auto& [p,power]:work.result()) {
        const int distance=std::min(p.x%32,p.x/32*32+32<length?32-p.x%32:32);
        if (power!=std::max(0,15-distance)) throw std::logic_error("wire strength mismatch");
        state.add(p.x);state.add(p.z);state.add(power);
    }
    return state.hash;
}

uint64_t timerRoundTrip() {
    BlockUpdateScheduler queue;
    for (int x=-16;x<0;++x) for (int z=-16;z<0;++z)
        queue.scheduleAt({x,1,z},EventKind::Water,150);
    for (int tick=0;tick<100;++tick) {
        auto paused=queue.pauseChunk(-1,-1,tick);
        if (paused.size()!=256 || queue.size()!=0) throw std::logic_error("incomplete chunk pause");
        queue.resumeChunk(paused,tick+1);
    }
    SimulationStateHasher state;
    const auto saved=queue.snapshot();
    for (const auto& e:saved.events) {
        if (e.due!=250) throw std::logic_error("paused time advanced");
        state.add(e.due);state.add(e.sequence);state.add(e.identity);
    }
    return state.hash;
}

std::unique_ptr<WorldRuntime> benchmarkWorld() {
    auto world=std::make_unique<WorldRuntime>();
    for (int cx=-4;cx<4;++cx) for (int cz=-4;cz<4;++cz) {
        auto* chunk=WorldRuntimeFixture::chunk(*world, cx,cz);
        chunk->generated=true;
        chunk->lifecycle=Chunk::LifecycleState::Renderable;
    }
    const int previous=Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE=6;
    world->streaming.update({.5,1,.5},0);
    Config::RENDER_DISTANCE=previous;
    return world;
}

void parallelBatchReplay() {
    for(const size_t threads:{1,2,4,8}) {
        auto world=benchmarkWorld();
        ThreadPool workers(threads);
        const auto owner=std::this_thread::get_id();
        bool invalid=true;
        BulkBlockEdit edit(8192,[&](size_t i,BulkBlockEdit::Group& group) {
            if(std::this_thread::get_id()!=owner)throw std::logic_error("worker touched edit source");
            const glm::ivec3 p{int(i%64)-32,invalid && i==515?Config::WORLD_MAX_Y:8,0};
            group.push_back({p,i>=8128?BlockId::STONE:BlockId::DIRT});
        });
        auto step=[&] {
            auto status=edit.step(world->edits,workers);
            if(threads>1) {
                if(status!=BulkBlockEdit::Result::Pending || edit.completed() ||
                   world->getBlock(0,8,0)!=BlockId::AIR)
                    throw std::logic_error("worker exposed uncommitted changes");
                workers.waitIdle();
                status=edit.step(world->edits,workers);
            }
            return status;
        };
        if(step()!=BulkBlockEdit::Result::Blocked || edit.completed() || world->getBlock(0,8,0)!=BlockId::AIR)
            throw std::logic_error("parallel validation lost atomicity");
        invalid=false;
        if(step()!=BulkBlockEdit::Result::Complete || edit.remaining())
            throw std::logic_error("parallel batch retry failed");
        for(int x=-32;x<32;++x)
            if(world->getBlock(x,8,0)!=BlockId::STONE)
                throw std::logic_error("parallel last write changed");
    }
}

void circuitTick(WorldRuntime& world,RedstoneWorkBudget budget) {
    size_t slices=0;
    while(!world.ticks.tickInteractiveBlocks([](const auto&){return false;},budget))
        if(++slices>1000000)throw std::logic_error("circuit failed to finish a logical tick");
}

uint8_t powerAt(WorldRuntime& world,glm::ivec3 p) {
    const auto state=blockState(world.getBlock(p.x,p.y,p.z));
    if(!state)throw std::logic_error("circuit component disappeared");
    return state->power;
}

uint64_t observerClock(int ticks,RedstoneWorkBudget budget) {
    auto world=benchmarkWorld();
    const glm::ivec3 left{-1,8,2},right{0,8,2};
    if(!world->placeRedstone(left,block({Kind::Observer,Face::West})) ||
       !world->placeRedstone(right,block({Kind::Observer,Face::East})))
        throw std::logic_error("observer clock placement failed");
    SimulationStateHasher digest;
    int last[2]={-1,-1};
    int run[2]={0,0};
    for(int i=0;i<ticks;++i) {
        circuitTick(*world,budget);
        int index=0;
        for(auto p:{left,right}) {
            const int signal=powerAt(*world,p);
            digest.add(signal);
            if(signal!=last[index]) {
                if(last[index]==15 && run[index]!=2)throw std::logic_error("observer high duration changed");
                run[index]=0;
                last[index]=signal;
            }
            if(++run[index]>8)throw std::logic_error("cross-chunk observer clock stopped");
            ++index;
        }
    }
    return digest.hash;
}

void isolatedCircuits(ThreadPool* workers=nullptr) {
    auto world=benchmarkWorld();
    world->setThreadPool(workers);
    const auto origin=[](int i){return glm::ivec3{-60+5*(i%25),10,-59+3*(i/25)};};
    for(int i=0;i<1000;++i) {
        const auto p=origin(i);
        for(int j=0;j<3;++j) {
            world->setBlock(p.x+j,9,p.z,BlockId::STONE);
            if(!world->placeRedstone(p+glm::ivec3(j,0,0),block({j?Kind::Dust:Kind::Lever,j?Face::North:Face::Up})))
                throw std::logic_error("independent circuit placement failed");
        }
    }
    circuitTick(*world,{});
    const auto initial=world->circuitGraphVisits();
    const auto source=origin(513);
    world->interactRedstone(source);
    circuitTick(*world,{});
    const auto local=world->circuitGraphVisits()-initial;
    for(int i=0;i<1000;++i)
        if(powerAt(*world,origin(i)+glm::ivec3(2,0,0))!=(i==513?14:0))
            throw std::logic_error("independent circuit output mismatch at "+std::to_string(i)+" power "+std::to_string(powerAt(*world,origin(i)+glm::ivec3(2,0,0))));
    std::cout<<"circuits=1000 initial_graph_visits="<<initial<<" local_graph_visits="<<local<<'\n';
    if(!local || initial<2000 || 10*local>initial)
        throw std::logic_error("local graph visits exceeded 10% of initial graph");
}

void deviceLocality() {
    auto world=benchmarkWorld();
    const auto origin=[](int i){return glm::ivec3{-61+5*(i%25),10,-59+3*(i/25)};};
    for(int i=0;i<1000;++i) {
        const auto p=origin(i);
        world->setBlock(p.x,9,p.z,BlockId::STONE);
        if(!world->placeRedstone(p,block({Kind::Lever,Face::Up})) ||
           !world->placeRedstone(p+glm::ivec3{1,0,0},block({Kind::Lamp})))
            throw std::logic_error("lamp fixture failed");
        world->setBlock(p.x+2,p.y,p.z,BlockId::TNT);
    }
    RedstoneWorkBudget reference;
    reference.referenceScan=true;
    circuitTick(*world,reference);
    const auto samples=WorldRuntimeFixture::circuitDeviceSamples(*world),consumers=WorldRuntimeFixture::circuitConsumerVisits(*world);
    if(samples!=2000 || consumers!=1000)throw std::logic_error("incomplete reference scan");
    circuitTick(*world,{});
    if(samples!=WorldRuntimeFixture::circuitDeviceSamples(*world) || consumers!=WorldRuntimeFixture::circuitConsumerVisits(*world))
        throw std::logic_error("idle circuit resampled");
    for(int i=0;i<9;++i)world->interactRedstone(origin(513));
    circuitTick(*world,{1,1});
    const auto local=WorldRuntimeFixture::circuitDeviceSamples(*world)-samples;
    const auto recipients=WorldRuntimeFixture::circuitConsumerVisits(*world)-consumers;
    if(local!=2 || recipients!=1)throw std::logic_error("duplicate or missing recipient");
    for(int i=0;i<1000;++i)
        if(powerAt(*world,origin(i)+glm::ivec3{1,0,0})!=(i==513?15:0))
            throw std::logic_error("wrong lamp output");
    std::cout<<"device_samples="<<samples<<" idle=0 local="<<local
             <<" consumer_visits="<<consumers<<" idle=0 local="<<recipients<<'\n';
}

// An empty neighboring chunk has no component lifecycle of its own. A
// frozen wire still needs a wakeup when that chunk becomes known again.
void emptySeamWakeup() {
    auto world=benchmarkWorld();
    for(int z=3;z<=5;++z)world->setBlock(-1,9,z,BlockId::STONE);
    if(!world->placeRedstone({-1,10,3},block({Kind::Lever,Face::Up})) ||
       !world->placeRedstone({-1,10,4},block({Kind::Dust})) ||
       !world->placeRedstone({-1,10,5},block({Kind::Lamp})))
        throw std::logic_error("edge fixture failed");
    circuitTick(*world,{});
    auto* edge=WorldRuntimeFixture::chunk(*world, 0,0);
    edge->generationInProgress=true;
    world->interactRedstone({-1,10,3});
    circuitTick(*world,{1,1});
    if(powerAt(*world,{-1,10,5}))throw std::logic_error("unknown edge drove lamp");
    edge->generationInProgress=false;
    circuitTick(*world,{1,1});
    if(!powerAt(*world,{-1,10,5}))throw std::logic_error("empty edge failed to wake lamp");
}

// Compare every committed tick, including serialized delay, observer and
// burnout data. The reference always samples every registered component.
void checkDeviceQueue() {
    auto queued=benchmarkWorld(),reference=benchmarkWorld();
    const glm::ivec3 chest{-2,10,-8},comparator{0,10,-8},observer{-3,10,-8};
    const glm::ivec3 source{-2,10,0},torch{0,10,8},support{0,9,8};
    const auto put=[](WorldRuntime& w,glm::ivec3 p,State state) {
        if(!w.placeRedstone(p,block(state)))throw std::logic_error("queue fixture failed");
    };
    for(auto* w:{queued.get(),reference.get()}) {
        for(int x=-3;x<=3;++x)for(int z:{-8,0,8})w->setBlock(x,9,z,BlockId::STONE);
        w->setBlock(-2,10,-8,BlockId::CHEST);
        w->setBlock(-1,10,-8,BlockId::STONE);
        put(*w,comparator,{Kind::Comparator,Face::East});
        put(*w,observer,{Kind::Observer,Face::West});
        put(*w,{1,10,-8},{Kind::Lamp});
        put(*w,source,{Kind::Lever,Face::Up});
        put(*w,{-1,10,0},{Kind::Dust});
        put(*w,{0,10,0},{Kind::Repeater,Face::East});
        put(*w,{1,10,0},{Kind::Lamp});
        put(*w,torch,{Kind::Torch,Face::Up,15});
        put(*w,{1,10,8},{Kind::Lamp});
        put(*w,support+glm::ivec3{0,0,1},{Kind::Lever,Face::South});
    }
    RedstoneWorkBudget full;
    full.referenceScan=true;
    for(int tick=0;tick<230;++tick) {
        for(auto* w:{queued.get(),reference.get()}) {
            if(tick==4 || tick==18) {
                auto* entity=w->getBlockEntity(chest);
                if(!entity)throw std::logic_error("missing chest");
                auto replacement = *entity;
                replacement.chest.fill(tick==4?ItemStack{ItemId::BREAD,64,0}:ItemStack{});
                w->edits.commitContainer(chest, std::move(replacement));
            }
            if(tick==3 || tick==4 || tick==15 || tick==23)w->interactRedstone(source);
            if(tick<48 && tick%3==0)w->interactRedstone(support+glm::ivec3{0,0,1});
            if(tick==24) {
                w->setBlock(0,10,0,BlockId::AIR);
                put(*w,{0,10,0},{Kind::Repeater,Face::East});
            }
        }
        circuitTick(*queued,{1,1});
        circuitTick(*reference,full);
        const WorldRuntime& a=*queued;
        const WorldRuntime& b=*reference;
        for(int x=-3;x<=2;++x)for(int z:{-8,0,8}) {
            const auto* left=a.getBlockEntity({x,10,z});
            const auto* right=b.getBlockEntity({x,10,z});
            if(a.getBlock(x,10,z)!=b.getBlock(x,10,z) || bool(left)!=bool(right) ||
               (left && left->circuitState!=right->circuitState))
                throw std::logic_error("device reference mismatch at tick "+std::to_string(tick)+
                    " x="+std::to_string(x)+" z="+std::to_string(z));
        }
        if(powerAt(*queued,observer))throw std::logic_error("container content pulsed observer");
        if(tick==10 && !powerAt(*queued,comparator))throw std::logic_error("missed rear container");
        if(tick==12 && powerAt(*queued,{1,10,0}))throw std::logic_error("repeater lamp latched");
        if((tick==60 && powerAt(*queued,torch)) || (tick==220 && !powerAt(*queued,torch)))
            throw std::logic_error("torch cooldown changed");
    }
}

uint64_t gravityReplay(int width,int layers) {
    auto world=benchmarkWorld();
    EntityManager entities(*world);
    Player player(*world);
    player.setPosition({.5,20,.5});
    auto rules=world->gameRules();
    rules.set(GameRuleId::SpawnMobs,{GameRuleType::Boolean,0});
    world->ticks.setGameRules(rules);
    const auto fill=[&](int y,BlockId block) {
        for(int x=0;x<width;++x) for(int z=0;z<width;++z)
            world->setBlock(x-width/2,y,z-width/2,block);
    };
    fill(0,BlockId::STONE);
    fill(6,BlockId::STONE);
    for(int i=1;i<=layers;++i)fill(6+i,BlockId::SAND);
    fill(6,BlockId::AIR);
    SimulationStateHasher state;
    for(int tick=1;tick<=layers*4+100;++tick) {
        world->ticks.tickInteractiveBlocks([](const auto&){return false;});
        entities.update(player,.05f,true,true,false,false,false,false,tick);
        state.add(entities.entities().size());
    }
    if(!entities.entities().empty())throw std::logic_error("unexpected drops or suspended sand");
    for(int x=0;x<width;++x) for(int z=0;z<width;++z)
        for(int y=1;y<=layers+6;++y) {
            const auto id=world->getBlock(x-width/2,y,z-width/2);
            if(id!=(y<=layers?BlockId::SAND:BlockId::AIR))
                throw std::logic_error("sand column did not settle exactly");
            state.add(uint16_t(id));
        }
    return state.hash;
}

// Match the ordinary queue's X/Y/Z visit order and remove decayed leaves
// immediately. Each reference search starts cold. Count expanded leaf cells
// (six-neighbor queries), using the same unit as World::naturalStats().
uint64_t independentCanopySearches(int width) {
    const auto index=[width](glm::ivec3 p){return (p.x*10+p.y-1)*width+p.z;};
    std::vector<int> seen(width*width*10,-1);
    std::vector<bool> present(seen.size(),true);
    std::vector<glm::ivec3> frontier;
    uint64_t expanded=0;
    for(int x=0;x<width;++x)for(int y=1;y<=10;++y)for(int z=0;z<width;++z) {
        const glm::ivec3 start{x,y,z};
        const int root=index(start);
        frontier.clear();
        frontier.push_back(start);
        seen[root]=root;
        bool connected=false;
        size_t first=0;
        for(int depth=0;depth<6 && !connected;++depth) {
            const auto end=frontier.size();
            while(first<end && !connected) {
                const auto p=frontier[first++];
                ++expanded;
                for(int side=0;side<FACE_COUNT;++side) {
                    const auto q=p+faceOffset(static_cast<FaceDir>(side));
                    if(q.x<0 || q.x>=width || q.z<0 || q.z>=width || q.y>10)continue;
                    if(!q.y) {connected=true;break;}
                    const auto neighbor=index(q);
                    if(depth<5 && present[neighbor] && seen[neighbor]!=root) {
                        seen[neighbor]=root;
                        frontier.push_back(q);
                    }
                }
            }
        }
        if(connected!=(y<=6))throw std::logic_error("reference canopy differs from six-step rule");
        present[root]=connected;
    }
    return expanded;
}

uint64_t canopyReplay(int width,bool report=false,ThreadPool* workers=nullptr) {
    auto world=benchmarkWorld();
    world->setThreadPool(workers);
    // Ten layers. The lower six are connected to wood and the rest decay.
    size_t remaining=size_t(width)*width*10;
    for(int x=0;x<width;++x) for(int z=0;z<width;++z) {
        const int wx=x-width/2,wz=z-width/2;
        world->setBlock(wx,0,wz,BlockId::WOOD);
        for(int y=1;y<=10;++y) {
            world->setBlock(wx,y,wz,BlockId::LEAVES);
            WorldRuntimeFixture::simulation(*world).onRandomTick({wx,y,wz},BlockId::LEAVES,0,remaining);
        }
    }
    if(remaining)throw std::logic_error("leaf selection failed");
    for(int i=0;i<2000 && world->queuedUpdates();++i)
        world->ticks.tickInteractiveBlocks([](const auto&){return false;});
    SimulationStateHasher state;
    if(report) {
        const auto cold=independentCanopySearches(width);
        const auto expanded=world->naturalStats().leafNodes;
        std::cout<<"canopy expanded_nodes="<<expanded<<" independent_nodes="<<cold<<'\n';
        if(!expanded || expanded*2>cold)throw std::logic_error("canopy reduction below 50 percent");
    }
    for(int x=0;x<width;++x) for(int z=0;z<width;++z) for(int y=1;y<=10;++y) {
        const auto id=world->getBlock(x-width/2,y,z-width/2);
        if(id!=(y<=6?BlockId::LEAVES:BlockId::AIR))
            throw std::logic_error("invalid six-step leaf connectivity");
        state.add(uint16_t(id));
    }
    return state.hash;
}

void batchModeReplay() {
    auto chunk=std::make_unique<Chunk>(-1,0);
    chunk->captureBaseSnapshot();
    const auto before=chunk->readSectionCounts();
    std::vector<BlockEdit> writes{{{0,0,0},BlockId::LEAVES},{{16,0,0},BlockId::STONE}};
    bool rejected=false;
    try {chunk->installBlockBatch(BlockEditMode::Generation,writes);}
    catch(const std::invalid_argument&){rejected=true;}
    if(!rejected || chunk->blockRevision()!=before.revision)
        throw std::logic_error("invalid generation batch partially applied");
    writes.pop_back();
    chunk->installBlockBatch(BlockEditMode::Generation,writes);
    chunk->publishSectionCounts(before);
    if(chunk->randomTickCounts()[4]!=1)throw std::logic_error("stale section index accepted");
    writes[0].block=BlockId::STONE;
    chunk->installBlockBatch(BlockEditMode::Restore,writes);
    if(chunk->getBlock(0,0,0)!=BlockId::STONE || chunk->randomTickCounts()[4] ||
       chunk->baseSnapshot()[4096*4]!=uint16_t(BlockId::LEAVES))
        throw std::logic_error("restore corrupted generated base");
    auto world=benchmarkWorld();
    auto blast=world->edits.beginBlockEditBatch(BlockEditMode::Explosion);
    blast.setBlock({0,10,0},BlockId::STONE);
    if(blast.commit())throw std::logic_error("explosion placed a block");
    auto single=world->edits.beginBlockEditBatch(BlockEditMode::Normal);
    single.setBlock({-1,10,0},BlockId::STONE);
    single.setBlock({0,10,0},BlockId::STONE);
    if(single.commit())throw std::logic_error("normal edit split a group");
    size_t publications = 0;
    world->setTransactionSink([&](auto){ ++publications; });
    auto group=world->edits.beginBlockEditBatch(BlockEditMode::Atomic);
    group.setBlock({-1,10,0},BlockId::STONE);
    group.setBlock({0,10,0},BlockId::STONE);
    if(!group.commit() || publications!=1)
        throw std::logic_error("atomic seam edit lost publication");
}

uint64_t fluidReplay(int width,bool interrupt) {
    auto world=benchmarkWorld();
    const int lo=-width/2,hi=lo+width;
    for(int x=lo-1;x<=hi;++x) for(int z=lo-1;z<=hi;++z) {
        world->setBlock(x,0,z,BlockId::STONE);
        if(x==lo-1 || x==hi || z==lo-1 || z==hi)
            for(int y=1;y<=10;++y)world->setBlock(x,y,z,BlockId::STONE);
    }
    for(int x=lo;x<hi;++x) for(int z=lo;z<hi;++z)
        world->setBlock(x,10,z,BlockId::WATER);
    SimulationStateHasher state;
    uint64_t changed=0;
    for(uint64_t tick=1;tick<=10000;++tick) {
        if(interrupt) {
            const auto paused=world->ticks.tickFluids(tick,FluidTickBudget{
                Config::FLUID_UPDATES_PER_TICK,std::chrono::steady_clock::time_point::min()});
            if(paused.examined || paused.changed)throw std::logic_error("expired slice did work");
        }
        const auto stats=world->ticks.tickFluids(tick,FluidTickBudget{});
        if(stats.examined>Config::FLUID_UPDATES_PER_TICK)
            throw std::logic_error("fluid logical budget exceeded");
        changed+=stats.changed;
        state.add(stats.examined);
        state.add(stats.changed);
        state.add(stats.queueSize);
        if(stats.queueSize)continue;
        if(changed<uint64_t(width)*width*9)throw std::logic_error("missing flow transitions");
        for(int x=lo;x<hi;++x) for(int z=lo;z<hi;++z) for(int y=1;y<=10;++y) {
            const auto block=world->getBlock(x,y,z);
            if(!isWater(block))throw std::logic_error("flow left a dry cell");
            state.add(uint16_t(block));
        }
        return state.hash;
    }
    throw std::logic_error("fluid basin failed to settle");
}

uint64_t bulkReplay(size_t count,bool report=false) {
    auto world=benchmarkWorld();
    const auto position=[](size_t i) {
        return glm::ivec3{int(i%100)-50,1+int(i/10000),int(i/100%100)-50};
    };
    BulkBlockEdit bulk(count,[&](size_t index,BulkBlockEdit::Group& group) {
        group.push_back({position(index),BlockId::STONE});
    });
    while (bulk.remaining()) {
        const auto before=bulk.completed();
        if (bulk.step(world->edits)==BulkBlockEdit::Result::Blocked ||
            bulk.completed()<=before || bulk.completed()-before>Config::BULK_EDIT_SLICE)
            throw std::logic_error("bulk cursor stalled or exceeded slice");
    }
    const auto& stats=world->naturalStats();
    if(report)std::cout<<"bulk skipped="<<stats.batchSkipped<<" candidates="<<7*count<<'\n';
    if (stats.batchChanges!=count || stats.batchSkipped*5<7*count*4)
        throw std::logic_error("bulk support checks reduced by less than 80%");
    SimulationStateHasher state;
    for (size_t i=0;i<count;++i) {
        const auto p=position(i);
        const auto block=world->getLoadedBlock(p.x,p.y,p.z);
        if (!block || *block!=BlockId::STONE) throw std::logic_error("missing bulk edit");
        state.add(uint16_t(*block));
    }
    state.add(world->queuedUpdates());
    return state.hash;
}

struct SimulationReplay {
    std::vector<uint64_t> ticks;
    void run(int count,size_t slice) {
        BlockUpdateScheduler queue;
        for(int i=0;i<count;++i) {
            Position p{i%64-32,i%256,i/64};
            queue.scheduleAt(p,EventKind::Water,1+i%20);
            queue.scheduleAt(p,EventKind::Water,21);
            queue.scheduleAt(p,EventKind::Gravity,1+i%20);
            queue.schedule(p,i+1,EventKind::Output,i%16,1+i%20);
        }
        if(queue.size()!=3ULL*count)throw std::logic_error("lost coexisting timers");
        SimulationStateHasher state;
        auto visit=[&](const Event& e) {
            state.add(e.due);state.add(uint8_t(e.kind));state.add(e.position.x);
            state.add(e.position.y);state.add(e.position.z);state.add(e.value);
        };
        for(int tick=1;tick<=20;++tick) {
            while(queue.due(EventKind::Gravity,tick))visit(queue.pop(EventKind::Gravity));
            while(!queue.advance(slice,[](Position,uint64_t){return true;},visit)) {}
            while(queue.due(EventKind::Water,tick))visit(queue.pop(EventKind::Water));
            state.add(queue.size());ticks.push_back(state.hash);
        }
        if(queue.size() || queue.stats.executed!=3ULL*count || queue.stats.duplicates!=uint64_t(count))
            throw std::logic_error("invalid queue statistics");
    }
};
}
int main(int argc,char** argv) {
    using Clock=std::chrono::steady_clock;
    if (argc>1 && std::string_view(argv[1])=="--circuits") {
        try {
            deviceLocality();
            checkDeviceQueue();
            emptySeamWakeup();
            isolatedCircuits();
            const auto normal=observerClock(10000,{});
            if(normal!=observerClock(10000,{1,1}))throw std::logic_error("clock diverged across budgets");
            std::cout<<"clock_ticks=10000 digest="<<normal<<'\n';
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<error.what()<<'\n';
            return 1;
        }
    }
    if (argc>1 && std::string_view(argv[1])=="--verify-large") {
        const auto gravity=gravityReplay(50,4);
        const auto canopy=canopyReplay(100,true);
        const auto bulk=bulkReplay(1000000,true);
        const auto fluid=fluidReplay(100,false);
        if(fluidReplay(100,true)!=fluid)throw std::logic_error("sliced pool mismatch");
        std::cout<<"gravity="<<gravity<<" canopy="<<canopy<<" bulk="<<bulk<<" fluid="<<fluid<<'\n';
        return 0;
    }
    if (argc>1 && std::string_view(argv[1])=="--bulk") {
        SimulationProfiler::measure("bulk blocks=1000000",[]{return bulkReplay(1000000);});
        return 0;
    }
    if (argc>1 && std::string_view(argv[1])=="--natural") {
        SimulationProfiler::measure("gravity blocks=10000",[]{return gravityReplay(50,4);});
        SimulationProfiler::measure("canopy leaves=100000",[]{return canopyReplay(100);});
        return 0;
    }
    if (argc>1 && std::string_view(argv[1])=="--fluid") {
        SimulationProfiler::measure("fluid cells=100000",[]{return fluidReplay(100,false);});
        return 0;
    }
    const bool check=argc>1 && std::string_view(argv[1])=="--check";
    if(check) {
        parallelBatchReplay();
        batchModeReplay();
        deviceLocality();
        checkDeviceQueue();
        emptySeamWakeup();
        gravityReplay(4,4);
        const auto serial=canopyReplay(8);
        for(size_t count:{1,2,4,8}) {
            ThreadPool workers(count);
            if(canopyReplay(8,false,&workers)!=serial)
                throw std::logic_error("worker canopy differed from serial");
            isolatedCircuits(&workers);
        }
        if (fluidReplay(8,true)!=fluidReplay(8,false)) return 12;
    }
    const int count=check?1000:100000;
    BlockUpdateScheduler restored;
    const Position a{-17,1,-1},b{0,2,0};
    restored.scheduleAt(a,EventKind::Water,10);
    restored.scheduleAt(b,EventKind::Water,10);
    restored.scheduleAt(a,EventKind::Support,4,1);
    const auto paused=restored.pauseChunk(-2,-1,3);
    if (paused.size()!=2 || restored.size()!=1 || restored.fluids!=1) return 2;
    restored.resumeChunk(paused,3);
    if (restored.pop(EventKind::Water).position!=a ||
        restored.pop(EventKind::Water).position!=b ||
        restored.pop(EventKind::Gravity).kind!=EventKind::Support ||
        !restored.timerChunks.empty()) return 3;
    const Position cell{3,0,-1};
    restored.scheduleAt(cell,EventKind::Gravity,5);
    const auto stale=restored.chunkEvents(0,-1).at(0);
    restored.cancelKind(cell,EventKind::Gravity);
    restored.scheduleAt(cell,EventKind::Gravity,5);
    restored.eraseEvent(stale);
    if (restored.size()!=1 || restored.hasScheduledTick({cell,stale.identity,EventKind::Gravity}))
        return 4;
    // A mid-tick restore must resume the current circuit phase, preserving
    // interleaved timers and rejecting a stale cancellation.
    restored.schedule(a,7,EventKind::Output,15,1);
    restored.schedule(b,8,EventKind::Output,1,1);
    restored.scheduleAt(a,EventKind::Lava,3);
    auto valid=[](Position,uint64_t){return true;};
    if (restored.advance(1,valid,[](const Event&){})) return 5;
    BlockUpdateScheduler resumed;
    const auto snapshot=restored.snapshot();
    resumed.restore(snapshot);
    if (!resumed.pendingTick() || resumed.tick()!=1 || resumed.size()!=3 ||
        resumed.fluids!=1 || resumed.cancel({cell,stale.identity,EventKind::Gravity})) return 6;
    resumed.trace.enabled=true;
    resumed.trace.position=b;
    if (!resumed.advance(1,valid,[](const Event&){}) || resumed.tick()!=1 ||
        resumed.trace.history.size()!=1 || resumed.trace.history.back().event.identity!=8) return 7;
    resumed.pop(EventKind::Water);
    if (resumed.trace.history.size()!=1 || resumed.fluids!=0) return 8;
    auto corrupt=snapshot;
    corrupt.events.push_back(corrupt.events.back());
    try { resumed.restore(corrupt); return 9; }
    catch (const std::invalid_argument&) {}
    if (resumed.size()!=1 || resumed.pendingTick()) return 10;
    if (wireReplay(3,128,1)!=wireReplay(3,128,8192)) return 11;
    if (!check) {
        SimulationProfiler::measure("chunk_pause cycles=100",timerRoundTrip);
        SimulationProfiler::measure("independent_wires groups=1000",[]{return wireReplay(1000,15,8192);});
        SimulationProfiler::measure("connected_wires nodes=10000",[]{return wireReplay(1,10000,8192);});
        SimulationProfiler::measure("idle_scheduler ticks=10000",[]{
            BlockUpdateScheduler queue;
            SimulationStateHasher state;
            for (int i=0;i<10000;++i) {
                queue.advance(1,[](Position,uint64_t){return true;},[](const Event&){});
                state.add(queue.tick());
            }
            return state.hash;
        });
    }
    SimulationReplay reference;
    reference.run(count,4096);
    if (argc>1 && std::string_view(argv[1])=="--slices") {
        for(size_t slice:{1,7,64,512,4096}) {
            SimulationProfiler::measure("scheduler slice="+std::to_string(slice),[&] {
                SimulationReplay replay;
                replay.run(count,slice);
                if(replay.ticks!=reference.ticks)throw std::logic_error("scheduler slice diverged");
                return replay.ticks.back();
            });
        }
        return 0;
    }
    std::vector<double> samples;
    for(size_t slice:{1,7,64,512,4096}) {
        const auto start=Clock::now();
        SimulationReplay replay;
        replay.run(count,slice);
        samples.push_back(std::chrono::duration<double,std::milli>(Clock::now()-start).count());
        for(size_t i=0;i<reference.ticks.size();++i)
            if(reference.ticks[i]!=replay.ticks[i]) {
                std::cerr<<"scheduler divergence at tick "<<i+1<<'\n';
                return 1;
            }
    }
    std::sort(samples.begin(),samples.end());
    std::cout<<"scheduler events="<<3*count<<" median_ms="<<samples[2]
             <<" hash="<<reference.ticks.back()<<'\n';
}
