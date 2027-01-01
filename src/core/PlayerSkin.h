#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace Skins {
constexpr size_t MaxFile = 1024 * 1024;
constexpr uint8_t All = 63;
constexpr uint8_t Custom = 4;
enum Part { Head, Body, LeftArm, RightArm, LeftLeg, RightLeg, Count };
enum Face { Front, Back, SideA, SideB, Top, Bottom };
struct Rect { int x, y, w, h; };
struct Box { int x, y, outerX, outerY, w, h, depth; };
inline constexpr Box layout[] = {
    {0,0,32,0,8,8,8}, {16,16,16,32,8,12,4},
    {32,48,48,48,4,12,4}, {40,16,40,32,4,12,4},
    {16,48,0,48,4,12,4}, {0,16,0,32,4,12,4}
};
inline Rect face(int part, int side, bool outer, bool slim) {
    const auto b=layout[part];
    const int x=outer?b.outerX:b.x, y=outer?b.outerY:b.y, d=b.depth;
    const int w=b.w-(slim && (part==LeftArm || part==RightArm));
    switch(side) {
        case Front: return {x+d,y+d,w,b.h};
        case Back: return {x+2*d+w,y+d,w,b.h};
        case SideA: return {x,y+d,d,b.h};
        case SideB: return {x+d+w,y+d,d,b.h};
        case Top: return {x+d,y,w,d};
        default: return {x+d+w,y,w,d};
    }
}
using Pixels = std::array<uint8_t,64*64*4>;
struct Appearance {
    uint8_t preset=0;
    bool slim=false;
    uint8_t layers=All;
    std::shared_ptr<const Pixels> custom;
    bool operator==(const Appearance&) const = default;
};
Appearance preset(uint8_t id);
Appearance decode(std::span<const uint8_t> png);
// Materialize only the faces used by the selected model. Never transmit the original file.
Pixels visible(const Appearance& skin);
}
