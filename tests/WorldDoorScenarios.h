#pragma once

#include "world/ChunkMeshBuilder.h"
#include "world/RedstoneBlocks.h"

void testAttachmentMeshes() {
    require(orientedDecoration(BlockId::TORCH,FaceDir::BOTTOM)==BlockId::AIR,
            "torches cannot hang from ceilings");
    for (auto face : {FaceDir::TOP,FaceDir::FRONT,FaceDir::BACK,FaceDir::RIGHT,FaceDir::LEFT}) {
        const auto torch=orientedDecoration(BlockId::TORCH,face);
        require(attachmentFace(torch)==face && itemForBlock(torch)==ItemId::TORCH &&
                getLightEmission(torch)==14 && isReplaceableByFluid(torch) &&
                getFaceTexture(torch,face)==BlockTexture::Torch,"torch state lost its material or behavior");
        const auto red=Redstone::block({Redstone::Kind::Torch,Redstone::Face(face),15});
        for (auto id : {torch,red}) {
            Chunk chunk(-1,-1);
            chunk.setBlock(8,211,8,id);
            int maxima[16][16];chunk.copyColumnMaxY(maxima);ChunkMesh mesh;
            mesh.build(-16,-16,chunk.rawBlocks(),maxima,[](int,int,int){return BlockId::AIR;},
                       [](int,int,int){return LightSample{15,0};});
            const size_t faces = id==red ? 10 : 6;
            require(mesh.vertices.size()==faces*4 && mesh.opaqueIndexCount==faces*6 && !mesh.translucentIndexCount &&
                    mesh.shadowCasterIndexOffset==faces*6 && mesh.shadowCasterIndexCount==faces*6 &&
                    mesh.indexCount==faces*12,"torch shaft or shadow indices missing");
            const auto selection=blockSelectionBoxes(id);
            require(!blockCollisionBoxes(id).count && selection.count==1,"torch collision or selection");
            const auto n=glm::vec3(faceOffset(face));
            for (const auto& v:mesh.vertices) {
                const auto p=glm::vec3(v.px-8,v.py-211,v.pz-8);
                require(glm::all(glm::greaterThanEqual(p,selection.boxes[0].min)) &&
                        glm::all(glm::lessThanEqual(p,selection.boxes[0].max)),"torch outside selection");
                if (face==FaceDir::TOP) continue;
                const float d=glm::dot(p-glm::vec3(.5f),n)+.5f;
                if (p.y < .3f) require(d < .13f,"wall torch foot left the support");
                else if (p.y > .75f) require(d > .23f,"wall torch tip did not slope away from support");
                else require(id==red && p.y>.64f && p.y<.71f && d>.18f && d<.32f,
                             "redstone cap seam separated from the shaft");
            }
        }
    }
}

void testAttachmentSupport(WorldRuntime& world) {
    const glm::ivec3 pos(2,212,3);
    const auto wall=BlockId::WALL_TORCH_EAST;
    require(!world.placePlayerBlock(pos,wall) && !world.placePlayerBlock(pos,BlockId::TORCH) &&
            world.effects.takeSupportDrops().empty(),"unsupported placement produced loot");
    world.setBlock(2,211,3,BlockId::PLANKS_SLAB_BOTTOM);
    require(!world.placePlayerBlock(pos,BlockId::TORCH),"lower slab supported torch");
    world.setBlock(2,211,3,BlockId::PLANKS_SLAB_TOP);
    require(world.placePlayerBlock(pos,BlockId::TORCH),"upper slab rejected torch");
    world.setBlock(1,212,3,BlockId::STONE);
    world.setBlock(2,211,3,BlockId::AIR);
    require(world.getBlock(2,212,3)==BlockId::AIR && world.effects.takeSupportDrops().size()==1,
            "floor torch switched to nearby wall");
    require(world.placePlayerBlock(pos,wall),"wall placement failed");
    const auto hit=world.raycast({4.5,212.5,3.5},{-1,0,0},5);
    const auto miss=world.raycast({4.5,212.95,3.5},{-1,0,0},5);
    require(hit && hit->blockPos==pos && miss && miss->blockPos.x==1,"wall torch selection filled the voxel");
    world.setBlock(2,211,3,BlockId::STONE);
    world.setBlock(1,212,3,BlockId::PLANKS_SLAB_TOP);
    const auto drops=world.effects.takeSupportDrops();
    require(world.getBlock(2,212,3)==BlockId::AIR && drops.size()==1 &&
            drops[0].second.id==ItemId::TORCH && drops[0].second.count==1,"wall torch support loss");
    world.setBlock(2,211,3,BlockId::AIR);
    world.setBlock(1,212,3,BlockId::STONE);
    require(world.placePlayerBlock(pos,wall),"water fixture placement");
    world.setBlock(2,212,3,BlockId::WATER);
    require(world.effects.takeSupportDrops().size()==1,"water displaced a torch without a drop");
    world.setBlock(2,212,3,BlockId::AIR);
    for (auto base : {BlockId::AMETHYST_CLUSTER,BlockId::QUARTZ_CLUSTER}) {
        for (int f=0;f<FACE_COUNT;++f) {
            const auto face=FaceDir(f);
            const auto id=orientedDecoration(base,face);
            const auto q=pos-faceOffset(face);
            world.setBlock(q.x,q.y,q.z,BlockId::STONE);
            require(world.placePlayerBlock(pos,id) && itemForBlock(id)==itemForBlock(base),"cluster facing");
            world.setBlock(q.x,q.y,q.z,BlockId::AIR);
            require(world.getBlock(2,212,3)==BlockId::AIR && world.effects.takeSupportDrops().size()==1,"cluster survived");
        }
    }
    for (auto id : {BlockId::HANGING_ROOTS,BlockId::WEEPING_VINES,BlockId::POINTED_DRIPSTONE_DOWN}) {
        require(!world.placePlayerBlock(pos,id),"missing ceiling accepted");
        world.setBlock(2,213,3,BlockId::STONE);
        require(world.placePlayerBlock(pos,id),"ceiling placement failed");
        const bool chain=id!=BlockId::HANGING_ROOTS;
        if (chain) require(world.placePlayerBlock({2,211,3},id),"chain refused extension");
        world.setBlock(2,213,3,BlockId::AIR);
        require(world.getBlock(2,212,3)==BlockId::AIR && world.getBlock(2,211,3)==BlockId::AIR &&
                world.effects.takeSupportDrops().size()==(chain ? 2u : 1u),"hanging support did not cascade");
    }
}

// Behavioral integration: power follows local geometry and survives disk/streaming.
void testDoorsAndButtons() {
    testAttachmentMeshes();
    size_t stateCount=0;
    for(uint16_t raw=static_cast<uint16_t>(BlockId::DOOR_FIRST);raw<static_cast<uint16_t>(BlockId::COUNT);++raw) {
        const auto id=static_cast<BlockId>(raw);
        DoorState ds; ButtonState bs;
        const bool door=decodeDoor(id,ds),button=decodeButton(id,bs);
        if(!door&&!button)continue;
        ++stateCount;
        require(door?doorBlock(ds)==id:buttonBlock(bs)==id,
            "interactive state encoding lost a serialized bit");
        require(itemForBlock(id)!=ItemId::EMPTY,"interactive state lost its inventory item");
    }
    require(stateCount==792,"append-only door/button state count");
    // A lone panel must hand off real geometry and shadow layers in every orientation.
    for(int facing=0;facing<4;++facing)for(int hinge=0;hinge<2;++hinge)for(int opened=0;opened<2;++opened) {
        Chunk chunk(-1,-1); DoorState ds;
        ds.direction=static_cast<BedDirection>(facing);ds.rightHinge=hinge;ds.open=opened;
        chunk.setBlock(8,211,8,doorBlock(ds));
        int maxima[16][16];chunk.copyColumnMaxY(maxima);ChunkMesh mesh;
        mesh.build(-16,-16,chunk.rawBlocks(),maxima,[](int,int,int){return BlockId::AIR;},
            [](int,int,int){return LightSample{15,0};});
        require(mesh.opaqueIndexCount==36 && mesh.translucentIndexCount==0 &&
            mesh.shadowCasterIndexOffset==36 && mesh.indexCount==72,
            "door panel index-layer handoff mismatch");
        const auto box=blockCollisionBoxes(doorBlock(ds)).boxes[0];
        for(const auto& v:mesh.vertices)
            require(v.px>=8+box.min.x && v.px<=8+box.max.x &&
                v.py>=211+box.min.y && v.py<=211+box.max.y &&
                v.pz>=8+box.min.z && v.pz<=8+box.max.z,"door mesh disagrees with movement collision");
    }
    const int oldDistance=Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE=1;
    const auto root=std::filesystem::temp_directory_path()/"minecraftc-doors-buttons";
    std::filesystem::remove_all(root);
    // Generation workers and the independent cache I/O lane must both stop
    // before cleanup. World destruction drains cache writes while its store
    // and thread pool are still alive.
    {
        SaveStore store(root); ThreadPool pool(2); WorldRuntime world;
        world.setThreadPool(&pool); world.setSaveStore(&store);
        world.resetForNewSeed(1001); loadTarget(world); generateTarget(world,pool);
        for(int x=-2;x<=3;++x)for(int z=0;z<=4;++z)for(int y=210;y<=214;++y)
            world.setBlock(x,y,z,BlockId::AIR);
        const glm::ivec3 doorPos(0,211,1), support(1,211,1), stonePos(1,211,2), woodPos(1,211,0);
        world.setBlock(0,210,1,BlockId::STONE);
        DoorState door;door.material=DoorMaterial::Iron;door.direction=BedDirection::South;
        require(world.placeDoor(doorPos,door),"iron door placement failed");
        ButtonState onDoor;onDoor.attachment=FaceDir::BACK;
        require(!world.placeButton({0,211,2},onDoor),"moving door accepted an attached button");
        require(world.interactDoor(doorPos),"iron door use must consume the interaction");
        require(decodeDoor(world.getBlock(0,211,1),door) && !door.open,"iron door opened manually");
        world.setBlock(support.x,support.y,support.z,BlockId::STONE);
        ButtonState stone;stone.material=DoorMaterial::Iron;stone.attachment=FaceDir::BACK;
        ButtonState wood;wood.material=DoorMaterial::Birch;wood.attachment=FaceDir::FRONT;
        require(world.placeButton(stonePos,stone) && world.placeButton(woodPos,wood),"supported button placement failed");
        require(world.activateButton(stonePos) && world.activateButton(woodPos),"button activation failed");
        DoorState upper;
        require(decodeDoor(world.getBlock(0,211,1),door) && door.open && door.powered &&
            decodeDoor(world.getBlock(0,212,1),upper) && upper.upper && upper.open && upper.powered,
            "local strong power did not synchronize both door halves");
        const auto ray=world.raycast({1.5,211.5,4.5},{0,0,-1},6);
        require(ray && ray->blockPos==stonePos,"button selection missed its narrow shape");
        require(blockCollisionBoxes(world.getBlock(1,211,2)).count==0,"button blocks movement");
        for(int tick=0;tick<20;++tick)world.ticks.tickInteractiveBlocks([](const auto&){return false;});
        require(decodeButton(world.getBlock(1,211,2),stone) && !stone.pressed &&
            decodeDoor(world.getBlock(0,211,1),door) && door.open,"stone timing or multi-button power failed");
        world.activateButton(woodPos); // Already pressed: does not reset the remaining ten ticks.
        for(int tick=0;tick<10;++tick)world.ticks.tickInteractiveBlocks([](const auto&){return false;});
        require(decodeDoor(world.getBlock(0,211,1),door) && !door.open && !door.powered,
            "last pulse did not close iron door or repeated use extended pulse");
        world.activateButton(woodPos);
        for(int tick=0;tick<10;++tick)world.ticks.tickInteractiveBlocks([](const auto&){return false;});
        world.setBlock(0,213,2,BlockId::STONE);
        require(world.placePlayerBlock({-1,213,2},BlockId::WALL_TORCH_WEST),"cross-chunk torch placement");
        world.saves.beginModifiedChunkAutosave();
        while(!world.saves.flushModifiedChunks(32)) {}
        drainWorkers(world,pool);world.resetForNewSeed(1001);
        // Simulate a save from before wall states existed, including an orphan.
        auto overrides=store.loadChunkOverrides(0,0);
        const auto legacy=uint32_t(Config::worldYToStorageY(240)*256+8*16+8);
        overrides.push_back({legacy,BlockId::TORCH});
        overrides.push_back({legacy+1,BlockId::STONE});
        overrides.push_back({legacy+4,BlockId::TORCH});
        store.saveChunkOverrides(0,0,overrides);
        loadTarget(world);generateTarget(world,pool);
        for(int tick=0;tick<19;++tick)world.ticks.tickInteractiveBlocks([](const auto&){return false;});
        require(decodeDoor(world.getBlock(0,211,1),door) && door.open,"saved button timer expired early");
        world.ticks.tickInteractiveBlocks([](const auto&){return false;});
        require(decodeDoor(world.getBlock(0,211,1),door) && !door.open,"saved button timer failed to release");
        require(world.getBlock(8,240,8)==BlockId::WALL_TORCH_WEST &&
                world.getBlock(12,240,8)==BlockId::AIR && world.effects.takeSupportDrops().size()==1,
                "legacy torches must find a wall or detach once");
        require(world.getBlock(-1,213,2)==BlockId::WALL_TORCH_WEST,"saved torch lost its wall");
        world.setBlock(0,213,2,BlockId::AIR);
        require(world.getBlock(-1,213,2)==BlockId::AIR && world.effects.takeSupportDrops().size()==1,
                "cross-chunk torch did not detach exactly once");
        world.activateButton(woodPos);
        for(int tick=0;tick<60;++tick)world.ticks.tickInteractiveBlocks([&](const auto& p){return p==woodPos;});
        require(decodeButton(world.getBlock(1,211,0),wood) && wood.pressed,"arrow did not hold wooden button");
        for(int tick=0;tick<30;++tick)world.ticks.tickInteractiveBlocks([](const auto&){return false;});
        require(decodeButton(world.getBlock(1,211,0),wood) && !wood.pressed,"removed arrow left button latched");
        world.activateButtonsAtArrow({1.5,211.5,2.03125});
        require(decodeButton(world.getBlock(1,211,2),stone) && !stone.pressed,"arrow activated stone button");
        world.activateButtonsAtArrow({1.5,211.5,.9375});
        require(decodeButton(world.getBlock(1,211,0),wood) && wood.pressed,"arrow impact failed to activate wood button");
        for(int tick=0;tick<30;++tick)world.ticks.tickInteractiveBlocks([](const auto&){return false;});
        world.setBlock(1,211,1,BlockId::GLASS);
        world.activateButton(woodPos);
        require(decodeDoor(world.getBlock(0,211,1),door) && !door.open,"transparent support conducted strong power");
        for(int tick=0;tick<30;++tick)world.ticks.tickInteractiveBlocks([](const auto&){return false;});
        world.setBlock(1,211,1,BlockId::STONE);
        // Power crosses a negative-coordinate chunk edge without recursive wiring.
        const glm::ivec3 edgeDoor(-1,211,3),edgeButton(0,211,4);
        world.setBlock(-1,210,3,BlockId::STONE);world.setBlock(0,211,3,BlockId::STONE);
        door.open=door.powered=door.upper=false;
        require(world.placeDoor(edgeDoor,door) && world.placeButton(edgeButton,stone),"boundary fixture placement failed");
        world.activateButton(edgeButton);
        require(decodeDoor(world.getBlock(-1,211,3),door) && door.open,"button power failed across negative chunk edge");
        for(int tick=0;tick<20;++tick)world.ticks.tickInteractiveBlocks([](const auto&){return false;});
        require(decodeDoor(world.getBlock(-1,211,3),door) && !door.open,"cross-boundary release failed");
        world.setBlock(0,212,1,BlockId::AIR);
        require(world.getBlock(0,211,1)==BlockId::AIR,"breaking upper door left lower half");
        door.material=DoorMaterial::Oak;door.open=door.powered=door.upper=false;
        require(world.placeDoor(doorPos,door) && world.setDoorOpen(doorPos,true),"wooden door interaction failed");
        require(!world.placeDoor(doorPos,door),"occupied door placement succeeded");
        world.setBlock(0,210,1,BlockId::AIR);
        require(world.getBlock(0,211,1)==BlockId::AIR && world.getBlock(0,212,1)==BlockId::AIR,
            "support removal left door halves");
        const auto drops=world.effects.takeSupportDrops();
        require(drops.size()==1 && drops[0].second.id==ItemId::OAK_DOOR,"door support dropped more than one item");
        world.setBlock(1,211,1,BlockId::AIR);
        require(world.getBlock(1,211,0)==BlockId::AIR && world.getBlock(1,211,2)==BlockId::AIR,
            "unsupported buttons remained installed");
        require(world.effects.takeSupportDrops().size()==2,"unsupported buttons did not drop once each");
        testAttachmentSupport(world);
        drainWorkers(world,pool);
    }
    Config::RENDER_DISTANCE=oldDistance;
    std::filesystem::remove_all(root);
}

void testRedstoneCircuits() {
    const int oldDistance=Config::RENDER_DISTANCE;Config::RENDER_DISTANCE=1;
    const auto root=std::filesystem::temp_directory_path()/("minecraftc-redstone-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    {
        SaveStore store(root);ThreadPool pool(2);WorldRuntime world;world.setThreadPool(&pool);world.setSaveStore(&store);
        world.resetForNewSeed(1001);loadTarget(world);generateTarget(world,pool);
        for(int x=-12;x<=12;++x)for(int z=5;z<=11;++z) {
            world.setBlock(x,210,z,BlockId::STONE);
            for(int y=211;y<=214;++y)world.setBlock(x,y,z,BlockId::AIR);
        }
        Redstone::State lever;lever.kind=Redstone::Kind::Lever;lever.facing=Redstone::Face::Up;
        require(world.placeRedstone({-9,211,8},Redstone::block(lever)),"lever placement");
        Redstone::State dust;
        for(int x=-8;x<=6;++x)require(world.placeRedstone({x,211,8},Redstone::block(dust)),"dust placement");
        DoorState door;door.material=DoorMaterial::Iron;
        require(world.placeDoor({7,211,8},door),"wired door placement");
        const auto tick=[&](int count){for(int i=0;i<count;++i)world.ticks.tickInteractiveBlocks([](const auto&){return false;});};
        require(world.interactRedstone({-9,211,8}),"lever interaction");tick(2);
        require(decodeDoor(world.getBlock(7,211,8),door)&&door.open,"fifteen-wire door did not open");
        for(int x=-8;x<=6;++x) {
            const auto state=Redstone::blockState(world.getBlock(x,211,8));
            require(state && state->power==15-(x+8),"world dust attenuation");
        }
        world.setBlock(0,211,8,BlockId::AIR);tick(2);
        require(decodeDoor(world.getBlock(7,211,8),door)&&!door.open,"cut wire retained power");
        require(world.placeRedstone({0,211,8},Redstone::block(dust)),"wire reconnect");tick(2);
        require(decodeDoor(world.getBlock(7,211,8),door)&&door.open,"reconnected wire did not power door");
        Redstone::State repeater;repeater.kind=Redstone::Kind::Repeater;repeater.facing=Redstone::Face::East;repeater.delay=2;
        world.setBlock(0,211,8,Redstone::block(repeater));tick(5);
        require(Redstone::blockState(world.getBlock(0,211,8))->power==15,"world repeater failed");
        require(Redstone::blockState(world.getBlock(1,211,8))->power==15,"repeater did not restore wire strength");
        world.interactRedstone({-9,211,8});tick(6);
        require(decodeDoor(world.getBlock(7,211,8),door)&&!door.open,"wired door did not depower");
        Redstone::State observer;observer.kind=Redstone::Kind::Observer;observer.facing=Redstone::Face::East;
        world.setBlock(0,211,10,Redstone::block(observer));tick(1);
        world.setBlock(-1,211,10,BlockId::STONE);tick(1);
        require(Redstone::blockState(world.getBlock(0,211,10))->power==0,"observer world pulse early");
        tick(1);require(Redstone::blockState(world.getBlock(0,211,10))->power==15,"observer world pulse missing");
        tick(2);require(Redstone::blockState(world.getBlock(0,211,10))->power==0,"observer world pulse stuck");
        world.setBlock(-9,210,8,BlockId::AIR);
        require(world.getBlock(-9,211,8)==BlockId::AIR,"unsupported lever survived");
        world.setBlock(-9,210,8,BlockId::STONE);
        require(world.placeRedstone({-9,211,8},Redstone::block(lever)),"restore lever after support loss");
        world.interactRedstone({-9,211,8});tick(1);
        require(Redstone::blockState(world.getBlock(0,211,8))->power==0,"saved repeater fixture already fired");
        world.saves.beginModifiedChunkAutosave();while(!world.saves.flushModifiedChunks(32)){}
        drainWorkers(world,pool);world.resetForNewSeed(1001);loadTarget(world);generateTarget(world,pool);
        tick(2);require(Redstone::blockState(world.getBlock(0,211,8))->power==0,"saved repeater delay expired early");
        tick(1);require(Redstone::blockState(world.getBlock(0,211,8))->power==15,"saved repeater delay restarted or was lost");
        world.interactRedstone({-9,211,8});tick(1);
        world.interactRedstone({-9,211,8});
        for(int i=0;i<6;++i) {
            tick(1);require(Redstone::blockState(world.getBlock(0,211,8))->power==15,"world repeater passed short off-pulse");
        }
        // Compare an eight-strength inventory input with eligible and ineligible
        // side sources. Inventory mutations must not trigger an observer.
        for(int x=-4;x<=4;++x)for(int z=6;z<=10;++z) {
            world.setBlock(x,220,z,BlockId::STONE);
            for(int y=221;y<=223;++y)world.setBlock(x,y,z,BlockId::AIR);
        }
        Redstone::State compare;compare.kind=Redstone::Kind::Comparator;compare.facing=Redstone::Face::East;
        world.setBlock(-1,221,8,BlockId::CHEST);
        auto* chest= WorldRuntimeFixture::entity(world, {-1,221,8});require(chest!=nullptr,"comparator chest fixture");
        for(int i=0;i<14;++i)chest->chest[i]={ItemId::STONE,64,0};
        world.setBlock(0,221,8,Redstone::block(compare));
        lever.alternate=true;world.setBlock(0,221,7,Redstone::block(lever));tick(3);
        const auto comparePower=[&](){return Redstone::blockState(world.getBlock(0,221,8))->power;};
        require(comparePower()==8,"lever incorrectly supplied comparator side input");
        Redstone::State torch;torch.kind=Redstone::Kind::Torch;torch.facing=Redstone::Face::Up;torch.power=15;
        world.setBlock(0,221,7,Redstone::block(torch));tick(4);
        require(comparePower()==8,"torch incorrectly supplied comparator side input");
        Redstone::State constant;constant.kind=Redstone::Kind::Block;constant.power=15;
        world.setBlock(0,221,7,Redstone::block(constant));tick(3);
        require(comparePower()==0,"redstone block failed comparator side input");
        // A side diode contributes its actual output face and analog strength.
        Redstone::State side;side.kind=Redstone::Kind::Comparator;side.facing=Redstone::Face::South;
        world.setBlock(0,221,6,BlockId::CHEST);
        auto* sideChest= WorldRuntimeFixture::entity(world, {0,221,6});require(sideChest!=nullptr,"side comparator chest fixture");
        for(int i=0;i<6;++i)sideChest->chest[i]={ItemId::STONE,64,0};
        world.setBlock(0,221,7,Redstone::block(side));tick(6);
        require(comparePower()==8,"comparison mode rejected weaker side diode");
        require(world.interactRedstone({0,221,8}),"switch comparator mode");tick(3);
        require(comparePower()==4,"world comparator subtraction");
        world.setBlock(0,221,7,BlockId::AIR);world.setBlock(0,221,6,BlockId::AIR);
        world.interactRedstone({0,221,8});
        // The rear solid block's strength fifteen takes precedence over a
        // container beyond it; weaker power must yield to the container read.
        world.setBlock(-2,221,8,BlockId::CHEST);
        auto* farChest= WorldRuntimeFixture::entity(world, {-2,221,8});require(farChest!=nullptr,"far comparator chest fixture");
        farChest->chest[0]={ItemId::STONE,1,0};
        world.setBlock(-1,221,8,BlockId::STONE);tick(3);
        require(comparePower()==1,"comparator failed to read through conductive block");
        auto wallLever=lever;wallLever.facing=Redstone::Face::North;
        world.setBlock(-1,221,7,Redstone::block(wallLever));tick(3);
        require(comparePower()==15,"strength fifteen did not override distant container");
        world.setBlock(-1,221,7,BlockId::AIR);tick(3);
        require(comparePower()==1,"container did not resume after rear block depowered");
        observer.facing=Redstone::Face::West;
        world.setBlock(-3,221,8,Redstone::block(observer));tick(4);
        farChest= WorldRuntimeFixture::entity(world, {-2,221,8});
        for(int i=0;i<14;++i)farChest->chest[i]={ItemId::STONE,64,0};
        for(int i=0;i<8;++i) {
            tick(1);require(Redstone::blockState(world.getBlock(-3,221,8))->power==0,"inventory mutation triggered observer");
        }
        require(comparePower()==8,"inventory change failed to update comparator");
        for(int x=-4;x<=3;++x)for(int z=6;z<=11;++z) {
            world.setBlock(x,230,z,BlockId::STONE);
            for(int y=231;y<=233;++y)world.setBlock(x,y,z,BlockId::AIR);
        }
        compare.alternate=false;
        world.setBlock(0,231,8,Redstone::block(compare));world.setBlock(-1,231,8,BlockId::STONE);
        wallLever.facing=Redstone::Face::West;
        world.setBlock(-2,231,8,Redstone::block(wallLever));tick(3);
        const auto conductedPower=[&](){return Redstone::blockState(world.getBlock(0,231,8))->power;};
        require(conductedPower()==15,"rear strongly charged block failed to power comparator");
        world.setBlock(-2,231,8,BlockId::STONE);
        world.setBlock(-3,231,8,Redstone::block(wallLever));tick(3);
        require(conductedPower()==0,"conductors relayed power through two solid blocks");
        world.setBlock(-2,231,8,Redstone::block(constant));tick(3);
        require(conductedPower()==0,"redstone block incorrectly charged adjacent conductor");
        world.setBlock(-1,231,8,Redstone::block(constant));tick(3);
        require(conductedPower()==15,"direct redstone block failed to power comparator");
        world.setBlock(0,231,10,Redstone::block(torch));
        world.setBlock(1,230,10,Redstone::block(constant));tick(3);
        require(Redstone::blockState(world.getBlock(0,231,10))->power==15,"redstone block incorrectly inverted torch through support");
        wallLever.facing=Redstone::Face::East;
        world.setBlock(1,230,10,Redstone::block(wallLever));tick(3);
        require(Redstone::blockState(world.getBlock(0,231,10))->power==0,"attached lever failed to invert torch");
        world.setBlock(0,230,10,BlockId::GLASS);tick(3);
        require(Redstone::blockState(world.getBlock(0,231,10))->power==15,"transparent support conducted power into torch");
        world.setBlock(0,230,10,Redstone::block(constant));tick(3);
        require(Redstone::blockState(world.getBlock(0,231,10))->power==0,"redstone block failed to invert attached torch");

        Redstone::State mover;mover.kind=Redstone::Kind::Piston;mover.facing=Redstone::Face::East;
        world.setBlock(-2,250,8,Redstone::block(mover));
        world.placePlayerBlock({-1,250,8},BlockId::LEAVES);
        world.setBlock(-3,250,8,Redstone::block(constant));
        tick(1);
        require(!world.pistonMotions().empty(),"leaf piston did not start");
        world.saves.beginModifiedChunkAutosave();while(!world.saves.flushModifiedChunks(32)){}
        drainWorkers(world,pool);world.resetForNewSeed(1001);loadTarget(world);generateTarget(world,pool);
        tick(4);
        size_t budget=2048;
        WorldRuntimeFixture::simulation(world).onRandomTick({0,250,8},BlockId::LEAVES,5,budget);
        tick(1);
        require(world.getBlock(0,250,8)==BlockId::LEAVES,"piston journal lost leaf provenance");

        world.setBlock(-2,250,10,Redstone::block(mover));
        world.setBlock(-1,249,10,BlockId::STONE);
        world.setBlock(-1,250,10,BlockId::GRAVEL);
        world.setBlock(-3,250,10,Redstone::block(constant));
        tick(6);
        const auto starts=world.takeFallingBlocks();
        require(std::count(starts.begin(),starts.end(),glm::ivec3(0,250,10))==1,"pushed gravel lost gravity");
        world.setBlock(5,250,10,BlockId::RED_SAND);
        tick(1);
        world.saves.beginModifiedChunkAutosave();while(!world.saves.flushModifiedChunks(32)){}
        drainWorkers(world,pool);world.resetForNewSeed(1001);loadTarget(world);generateTarget(world,pool);
        tick(1);
        const auto resumed=world.takeFallingBlocks();
        require(std::count(resumed.begin(),resumed.end(),glm::ivec3(5,250,10))==1,"gravity timer lost remaining tick");
        drainWorkers(world,pool);
    }
    // Warm chunks remain in CPU memory but are outside the active simulation.
    // Neither button release time nor component delay may elapse there.
    Config::RENDER_DISTANCE=0;
    {
        SaveStore store(root/"warm");ThreadPool pool(2);WorldRuntime world;
        world.setThreadPool(&pool);world.setSaveStore(&store);world.resetForNewSeed(1001);
        loadTarget(world);generateTarget(world,pool);
        for(int x=5;x<=11;++x)for(int z=6;z<=11;++z) {
            world.setBlock(x,220,z,BlockId::STONE);
            for(int y=221;y<=223;++y)world.setBlock(x,y,z,BlockId::AIR);
        }
        Redstone::State source;source.kind=Redstone::Kind::Lever;source.facing=Redstone::Face::Up;source.alternate=true;
        world.setBlock(7,221,8,Redstone::block(source));
        Redstone::State delayed;delayed.kind=Redstone::Kind::Repeater;delayed.facing=Redstone::Face::East;delayed.delay=4;
        world.setBlock(8,221,8,Redstone::block(delayed));
        ButtonState button;button.material=DoorMaterial::Iron;button.attachment=FaceDir::TOP;
        require(world.placeButton({8,221,10},button),"warm button placement");
        require(world.activateButton({8,221,10}),"warm button activation");
        const auto tick=[&](int count){for(int i=0;i<count;++i)world.ticks.tickInteractiveBlocks([](const auto&){return false;});};
        tick(2);
        auto* origin=WorldRuntimeFixture::chunk(world, 0,0);
        for(int i=0;i<400 && origin->lifecycle.load()!=Chunk::LifecycleState::Warm;++i) {
            world.streaming.update({16.5,64.0,.5},1);world.streaming.enqueueGeneration();world.streaming.processCompletedGenerations(false);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        require(origin->lifecycle.load()==Chunk::LifecycleState::Warm,"circuit fixture did not retire warm");
        tick(40);
        require(world.getBlockEntity({8,221,10})->buttonRemaining==18,"warm button consumed release time");
        world.streaming.update({.5,64.0,.5},1);world.streaming.enqueueGeneration();world.streaming.processCompletedGenerations(false);
        require(WorldRuntimeFixture::chunk(world, 0,0)==origin && origin->lifecycle.load()!=Chunk::LifecycleState::Warm,"warm circuit promotion");
        tick(5);require(Redstone::blockState(world.getBlock(8,221,8))->power==0,"warm repeater expired early");
        tick(1);require(Redstone::blockState(world.getBlock(8,221,8))->power==15,"warm repeater lost remaining delay");
        tick(11);require(decodeButton(world.getBlock(8,221,10),button)&&button.pressed,"promoted button released early");
        tick(1);require(decodeButton(world.getBlock(8,221,10),button)&&!button.pressed,"promoted button failed release");
        drainWorkers(world,pool);
    }
    std::filesystem::remove_all(root);
    Config::RENDER_DISTANCE=oldDistance;
}
