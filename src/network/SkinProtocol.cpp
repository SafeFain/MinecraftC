#include "network/SkinProtocol.h"
namespace Lan {
Message skinMessage(uint64_t id,const Skins::Appearance* skin) {
    Writer out;
    out.u64(id);
    if(skin) {
        out.u8(skin->preset);
        out.u8(skin->slim);
        out.u8(skin->layers);
        if(skin->preset==Skins::Custom) {
            const auto pixels=Skins::visible(*skin);
            out.bytes.insert(out.bytes.end(),pixels.begin(),pixels.end());
        }
    }
    return {MessageType::Skin,0,std::move(out.bytes)};
}

SkinUpdate readSkin(const Bytes& bytes) {
    Reader in(bytes);
    const auto id=in.u64();
    if(!in.remaining() && id) return {id,std::nullopt};
    const auto preset=in.u8(),slim=in.u8(),layers=in.u8();
    if(preset>Skins::Custom || slim>1 || layers>Skins::All)
        throw ProtocolError("Invalid skin configuration");
    Skins::Appearance result{preset,slim!=0,layers,{}};
    if(preset==Skins::Custom) {
        auto pixels=std::make_shared<Skins::Pixels>();
        if(in.remaining()!=pixels->size()) throw ProtocolError("Invalid skin payload");
        for(auto& byte:*pixels) byte=in.u8();
        result.custom=pixels;
        if(Skins::visible(result)!=*pixels) throw ProtocolError("Unexpected hidden skin data");
    }
    in.finish();
    return {id,result};
}
}
