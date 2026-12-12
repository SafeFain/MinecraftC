#version 450

layout(location=0) in vec2 uv;
layout(location=2) flat in vec2 tileOrigin;
layout(location=1) flat in float alphaCutout;
layout(set=0,binding=0) uniform sampler2D blockAtlas;

void main() {
    vec2 atlasUv=tileOrigin+(0.5+15.0*fract(uv))/vec2(textureSize(blockAtlas,0));
    if(alphaCutout>0.5&&textureLod(blockAtlas,atlasUv,0).a<0.35)discard;
}
