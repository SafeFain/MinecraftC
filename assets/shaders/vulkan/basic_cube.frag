#version 450
#extension GL_GOOGLE_include_directive : require
#include "daylight.glsl"
#define LIGHT_SET 1
#include "scene_light.glsl"
layout(location=1) in vec4 clipPosition;

layout(location = 0) in vec2 textureUv;
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outSurface;

layout(set = 0, binding = 0) uniform sampler2D blockTexture;
layout(push_constant) uniform FrameUniforms {
    mat4 modelViewProjection;
    vec4 atlasAndLighting;
    vec4 chunkOrigin;
    vec4 tint;
    vec4 worldLight;
} frame;

void main() {
    vec4 color=texture(blockTexture, textureUv)*frame.tint;
    bool hand=frame.worldLight.z>0.0;
    outSurface=vec4(0,0,0,hand?1.0:0.0);
    if(frame.worldLight.x>=0.0){
        vec4 pos=environment.inverseVP*clipPosition;
        vec3 p=pos.xyz/pos.w;
        if(hand){
            // The world VP rows include Vulkan's Y inversion, just like clipPosition.
            mat4 basis=transpose(environment.vp);
            p=normalize(basis[0].xyz)*clipPosition.x*frame.worldLight.z+
              normalize(basis[1].xyz)*clipPosition.y*frame.worldLight.w+
              basis[3].xyz*clipPosition.w;
        }
        vec3 n=normalize(cross(dFdy(p),dFdx(p)));
        vec3 direct=environment.directColorIntensity.rgb*environment.directColorIntensity.a;
        vec3 ambient=environment.ambientColorIntensity.rgb*environment.ambientColorIntensity.a;
        vec3 receiver=hand?environment.cameraPosition.xyz:p;
        vec3 receiverNormal=hand?vec3(0,1,0):n;
        color.rgb*=surfaceLight(n,environment.lightDirection.xyz,direct,ambient,
            frame.worldLight.xy,shadowVisibility(receiver,receiverNormal),1.0,environment.lightDirection.w,0.0);
        if(!hand)color.rgb=airPerspective(color.rgb,environment.fogColorDistance.rgb,
            length(p-environment.cameraPosition.xyz),environment.materialParams.z,
            environment.fogColorDistance.w,environment.weatherParams.y,frame.worldLight.x,environment.cameraPosition.w);
    }
    if(color.a<0.1)discard;
    if(frame.atlasAndLighting.w>0.5)
        color.rgb=pow(max(color.rgb,vec3(0.0)),vec3(1.0/2.2));
    outColor=color;
}
