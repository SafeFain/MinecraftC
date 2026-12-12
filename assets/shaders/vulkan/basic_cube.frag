#version 450
#extension GL_GOOGLE_include_directive : require
#include "daylight.glsl"
#define LIGHT_SET 1
#include "scene_light.glsl"
layout(location=1) in vec4 clipPosition;

layout(location = 0) in vec2 textureUv;
layout(location = 0) out vec4 outColor;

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
    if(frame.worldLight.x>=0.0){
        vec4 pos=environment.inverseVP*clipPosition;
        vec3 p=pos.xyz/pos.w;
        vec3 n=normalize(cross(dFdy(p),dFdx(p)));
        vec3 direct=environment.directColorIntensity.rgb*environment.directColorIntensity.a;
        vec3 ambient=environment.ambientColorIntensity.rgb*environment.ambientColorIntensity.a;
        color.rgb*=surfaceLight(n,environment.lightDirection.xyz,direct,ambient,
            frame.worldLight.xy,shadowVisibility(p,n),1.0,environment.lightDirection.w,0.0);
        color.rgb=airPerspective(color.rgb,environment.fogColorDistance.rgb,
            length(p-environment.cameraPosition.xyz),environment.materialParams.z,
            environment.fogColorDistance.w,environment.weatherParams.y,frame.worldLight.x);
    }
    if(color.a<0.1)discard;
    if(frame.atlasAndLighting.w>0.5)
        color.rgb=pow(max(color.rgb,vec3(0.0)),vec3(1.0/2.2));
    outColor=color;
}
