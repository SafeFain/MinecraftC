#pragma once
#include "core/PlayerSkin.h"
#include <glm/glm.hpp>

namespace Skins {
// Bind-space dimensions match the authored rig. Preview and in-world draws
// use the same faces, with U pointing right as seen from outside the box.
struct Surface {
    glm::vec3 origin,across,down,normal;
    Rect uv;
};
inline constexpr const char* joints[]={"head","body","arm_l","arm_r","leg_l","leg_r"};
inline Surface surface(int part,int side,bool outer,bool slim) {
    constexpr glm::vec3 centers[]={{0,1.55f,0},{0,1.03f,0},{-.36f,1.03f,0},
        {.36f,1.03f,0},{-.15f,.38f,0},{.15f,.38f,0}};
    constexpr glm::vec3 sizes[]={{.50f,.50f,.50f},{.52f,.68f,.34f},
        {.22f,.72f,.22f},{.22f,.72f,.22f},{.22f,.76f,.22f},{.22f,.76f,.22f}};
    constexpr glm::vec3 normals[]={{0,0,-1},{0,0,1},{1,0,0},{-1,0,0},{0,1,0},{0,-1,0}};
    constexpr glm::vec3 directions[]={{-1,0,0},{1,0,0},{0,0,-1},{0,0,1},{-1,0,0},{-1,0,0}};
    auto size=sizes[part];
    auto center=centers[part];
    if(slim && (part==LeftArm || part==RightArm)) {
        size.x*=.75f;
        center.x+=part==LeftArm?.0275f:-.0275f;
    }
    if(outer) size+=glm::vec3(part==Head?.058f:.026f);
    auto n=normals[side];
    auto u=directions[side]*size;
    auto v=(side>=Top?glm::vec3(0,0,-1):glm::vec3(0,-1,0))*size;
    return {center+(n*size-u-v)*.5f,u,v,n,face(part,side,outer,slim)};
}
}
