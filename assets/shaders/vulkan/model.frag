#version 450
#extension GL_GOOGLE_include_directive : require
#include "daylight.glsl"
#define LIGHT_SET 2
#include "scene_light.glsl"

layout(location=0) in vec2 uv;
layout(location=1) in vec3 normal;
layout(location=2) in vec3 worldPosition;
layout(set=0,binding=0) uniform sampler2D baseTexture;
layout(set=3,binding=0) uniform sampler2D emissionTexture;
struct ModelEnvironment {
    mat4 viewProjection;
    vec4 cameraFogStart;
    vec4 fogColorEnd;
    vec4 lightDirection;
    vec4 directColor;
    vec4 ambientColor;
    vec4 options;
};
struct ModelInstance {
    mat4 transform;
    vec4 baseColor;
    vec4 params;
    uvec4 indices;
    vec4 emission;
    vec4 accent;
};
layout(std430,set=1,binding=0) readonly buffer Environments { ModelEnvironment environments[]; };
layout(std430,set=1,binding=1) readonly buffer Instances { ModelInstance instances[]; };
layout(location=3) flat in uint instanceIndex;
layout(location=0) out vec4 outColor;
layout(location=1) out vec4 outSurface;
layout(location=2) out vec4 outGiSurface;
layout(location=3) out float opaqueDistance;

vec2 encodeNormal(vec3 n){
    n/=abs(n.x)+abs(n.y)+abs(n.z);
    vec2 encoded=n.xy;
    if(n.z<0.0)encoded=(1.0-abs(encoded.yx))*mix(vec2(-1.0),vec2(1.0),greaterThanEqual(encoded,vec2(0)));
    return encoded*0.5+0.5;
}

void main() {
    ModelInstance instance=instances[instanceIndex];
    ModelEnvironment data=environments[instance.indices.z];
    bool atlas=instance.accent.w>0.5;
    vec4 base=(instance.params.y>0.5?texture(baseTexture,uv):vec4(1.0))*instance.baseColor;
    vec4 mask=instance.emission.w>0.5?texture(emissionTexture,uv):vec4(1.0);
    if(atlas) base.rgb*=mix(vec3(1),instance.accent.rgb,mask.a);
    if(base.a<instance.params.x)discard;
    vec3 surfaceNormal=normalize(normal);
    vec3 light=normalize(data.lightDirection.xyz);
    vec3 viewDirection=normalize(data.cameraFogStart.xyz-worldPosition);
    vec2 local=unpackUnorm2x16(instance.indices.w);
    if(data.options.w>0.5) {
        // Camera-space skin. Match the held mesh pass's eye lighting and post-process mask.
        mat4 basis=transpose(environment.vp);
        vec3 n=normalize(basis[0].xyz)*surfaceNormal.x
              -normalize(basis[1].xyz)*surfaceNormal.y-basis[3].xyz*surfaceNormal.z;
        float eyeShadow=shadowVisibility(environment.cameraPosition.xyz,vec3(0,1,0));
        vec3 lit=surfaceLight(n,light,data.directColor.rgb,data.ambientColor.rgb,
            local,eyeShadow,1.0,data.options.y,0.0);
        outColor=vec4(base.rgb*lit+instance.emission.rgb*mask.rgb,base.a);
        outSurface=vec4(0,0,0,1);
        outGiSurface=vec4(0);
        opaqueDistance=0.0;
        return;
    }
    float roughness=0.86;
    float visible=shadowVisibility(worldPosition,surfaceNormal);
    vec3 color=base.rgb*surfaceLight(surfaceNormal,light,data.directColor.rgb,
        data.ambientColor.rgb,local,visible,1.0,data.options.y,0.0);
    vec3 halfDir=normalize(light+viewDirection);
    float sheen=pow(max(dot(surfaceNormal,halfDir),0.0),12.0)*0.028;
    color+=data.directColor.rgb*sheen*max(dot(surfaceNormal,light),0.0)*visible*local.x;
    color+=instance.emission.rgb*mask.rgb;
    color=airPerspective(color,data.fogColorEnd.rgb,length(worldPosition-data.cameraFogStart.xyz),
        data.fogColorEnd.w,max(data.fogColorEnd.w,data.options.z),data.options.x,local.x,environment.cameraPosition.w);
    if(instance.params.z>0.5)color=pow(max(color,vec3(0.0)),vec3(1.0/2.2));
    opaqueDistance=length(worldPosition-data.cameraFogStart.xyz);
    outColor=vec4(color,base.a);
    outSurface=vec4(encodeNormal(surfaceNormal),
        length(worldPosition-data.cameraFogStart.xyz),
        instance.params.w>0.5?0.0:roughness);
    outGiSurface=vec4(base.rgb,0.0);
}
