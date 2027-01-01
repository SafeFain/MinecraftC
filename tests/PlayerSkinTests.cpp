#include "core/SkinLibrary.h"
#include "network/SkinProtocol.h"
#include "player/SkinGeometry.h"
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok,const char* failure) {
    if(!ok) throw std::runtime_error(failure);
}
template<class Error,class F> void rejects(F f) {
    try { f(); } catch(const Error&) { return; }
    throw std::runtime_error("Bad skin accepted");
}
auto read(const char* path) {
    std::ifstream input(path,std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(input),{});
}
}
int main() try {
    using namespace Skins;
    auto legacy=decode(read("32.png"));
    auto modern=decode(read("64.png"));
    check(!legacy.slim && modern.slim,"Arm detection");
    check(legacy.custom->at((52*64+36)*4)==47,"Legacy arm was not mirrored");
    check(legacy.custom->at((52*64+20)*4)==7,"Legacy leg was not mirrored");
    check(legacy.custom->at((52*64+32)*4)==51 && legacy.custom->at((52*64+35)*4)==48,"Legacy arm side mapping");
    rejects<std::invalid_argument>([]{decode(read("128.png"));});
    rejects<std::invalid_argument>([]{decode(std::vector<uint8_t>(MaxFile+1));});
    auto broken=read("64.png");broken.resize(41);
    rejects<std::invalid_argument>([&]{decode(broken);});
    check(glm::length(surface(LeftArm,Front,false,true).across) <
          glm::length(surface(LeftArm,Front,false,false).across),"Slim geometry");
    for(int mask=0;mask<=All;++mask) {
        modern.layers=uint8_t(mask);
        auto pixels=visible(modern);
        for(int part=0;part<Count;++part) {
            const auto r=face(part,Front,true,true);
            check((pixels[(r.y*64+r.x)*4+3]>0)==bool(mask&(1<<part)),"Layer selection");
        }
        auto frame=Lan::skinMessage(7,&modern);
        auto result=Lan::readSkin(frame.payload);
        check(result.id==7 && result.skin && result.skin->layers==mask && result.skin->slim &&
              *result.skin->custom==pixels,"Room appearance round trip");
    }
    auto bad=Lan::skinMessage(1,&modern).payload;
    bad.at(11)=255;
    rejects<Lan::ProtocolError>([&]{Lan::readSkin(bad);});
    bad.pop_back();
    rejects<Lan::ProtocolError>([&]{Lan::readSkin(bad);});
    for(uint8_t id=0;id<Custom;++id) {
        auto outfit=preset(id);
        auto msg=Lan::skinMessage(0,&outfit);
        check(msg.payload.size()==11 && Lan::readSkin(msg.payload).skin==outfit,"Preset transfer");
        msg.payload.at(10)=128;
        rejects<Lan::ProtocolError>([&]{Lan::readSkin(msg.payload);});
    }
    check(!Lan::readSkin(Lan::skinMessage(3,nullptr).payload).skin,"Departure");
    Library lib("local");
    check(lib.add("Twin",legacy) && lib.add("Twin",modern),"Import");
    check(lib.rename(5,"Blue") && lib.apply(5,false,17) && lib.remove(4),"Change selection");
    std::filesystem::remove("64.png");
    Library restored("local");
    check(restored.current()==4 && restored.entries()[4].name=="Blue" &&
          !restored.active().slim && restored.active().layers==17 &&
          *restored.active().custom==*modern.custom,"Source or manual choice lost");
    check(!restored.remove(0) && restored.remove(4) && restored.current()==0,"Default fallback");
    std::ofstream("local/skins/library.cbor",std::ios::trunc)<<"bad";
    Library corrupt("local");
    check(!corrupt.readable() && !corrupt.apply(1,false,All) && corrupt.current()==0,"Corrupt library overwritten");
    return 0;
} catch(const std::exception& e) { std::cerr<<e.what()<<std::endl;return 1; }
