#pragma once
#include "core/PlayerSkin.h"
#include "network/Protocol.h"
#include <optional>

namespace Lan {
// The client always submits id zero. The host substitutes the admitted peer ID.
struct SkinUpdate {
    uint64_t id;
    std::optional<Skins::Appearance> skin;
};
Message skinMessage(uint64_t id,const Skins::Appearance* skin);
SkinUpdate readSkin(const Bytes& bytes);
}
