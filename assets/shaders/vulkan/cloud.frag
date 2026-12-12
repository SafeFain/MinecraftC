#version 450
#extension GL_GOOGLE_include_directive : require
#define LIGHT_SET 0
#include "scene_light.glsl"

layout(push_constant) uniform CloudUniforms {
    mat4 viewProjection;
    vec4 origin;
    vec4 color;
    vec4 lighting;
    vec4 nearRegion;
} cloud;
layout(location=0) flat in vec3 faceNormal;
layout(location=1) flat in uint faceVisible;
layout(location=2) in vec2 relativePosition;
layout(location=3) in vec3 viewRay;
layout(location=4) in vec2 cellUv;
layout(location=5) flat in vec4 density;
layout(location=6) flat in vec3 cellShape;
layout(location=0) out vec4 outColor;
void main(){
    if(faceVisible==0u)discard;
    // Match the chunk streamer's circular region after the far depth clear.
    // Outside it, retain the far terrain's occlusion of the background clouds.
    if(cloud.nearRegion.w>0.0){
        vec2 chunk=floor((relativePosition-cloud.nearRegion.xy)/cloud.nearRegion.w);
        if(dot(chunk,chunk)>cloud.nearRegion.z)discard;
    }
    vec3 sun=cloud.lighting.xyz;
    float distanceToEye=max(length(viewRay),0.001);
    vec3 eye=viewRay/distanceToEye;
    float detail=cloud.origin.w;
    float rain=cloud.lighting.w;
    // Interpolate the shared column field, not the two triangles of a quad.
    vec2 u=cellUv;
    vec2 rows=mix(density.xz,density.yw,u.x);
    float depth=mix(rows.x,rows.y,u.y);
    vec2 slope=vec2(mix(density.y-density.x,density.w-density.z,u.y),
                    rows.y-rows.x)*cellShape.xy;
    // A thinner column towards the light lets more light reach the underside.
    float path=clamp(depth+dot(slope,sun.xz)*detail,0.0,1.0);
    float transmission=exp2(-path*(2.1+1.6*(1.0-abs(sun.y))));
    // Recessed steps see more cloud than sky. Avoid a bright seam around
    // the lower shelf even when the sun faces its vertical surface.
    float shelter=cellShape.z<192.0?0.26:1.0;
    float up=(faceNormal.y*0.5+0.5)*shelter;
    float lateral=max(dot(faceNormal,sun),0.0)*shelter;
    float forward=pow(max(dot(eye,sun),0.0),6.0);
    vec3 beam=environment.directColorIntensity.rgb*environment.directColorIntensity.w;
    vec3 sky=mix(environment.horizon.rgb,environment.zenith.rgb,0.38);
    vec3 ambient=mix(cloud.color.rgb,sky,0.32-0.14*up);
    float shade=mix(0.84-0.25*depth,0.91,up);
    float scatter=transmission*(0.22+forward*(0.20+detail*0.20));
    vec3 color=ambient*shade+beam*(lateral*(0.15+0.10*up)+scatter);
    // Match the horizon gradually, including far LOD clouds past terrain.
    float haze=max(0.0,distanceToEye-160.0)*(0.00065+rain*0.0016);
    vec3 air=mix(environment.horizon.rgb,environment.zenith.rgb,
                 smoothstep(0.0,0.85,max(eye.y,0.0)));
    outColor=vec4(mix(air,color,exp(-haze)),1.0);
}
