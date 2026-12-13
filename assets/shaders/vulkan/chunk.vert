#version 450

layout(location=0) in vec3 inPosition;
layout(location=1) in vec4 inLighting;
layout(location=2) in vec3 inTileCoord;
layout(location=3) in float inFace;
layout(push_constant) uniform FrameUniforms {
    mat4 modelViewProjection;
    vec4 atlasAndLighting;
    vec4 chunkOrigin;
    vec4 tint;
    vec4 lodWorldOrigin;
} frame;
layout(set=1,binding=0) uniform ChunkEnvironment {
    vec4 cameraPosition;
    vec4 lightDirection;
    vec4 directColorIntensity;
    vec4 ambientColorIntensity;
    vec4 fogColorDistance;
    vec4 materialParams;
    vec4 weatherParams;
    vec4 visualParams;
    mat4 shadowMatrices[4];
    vec4 shadowSplits;
    vec4 shadowOptions;
    uvec4 materialOrigin;
    vec4 materialOriginFraction;
} environment;
layout(location=0) out vec4 lighting;
layout(location=1) out vec2 tileUv;
layout(location=2) flat out float tile;
layout(location=3) flat out float face;
layout(location=4) out vec3 worldPosition;
layout(location=5) out vec3 materialPosition;
layout(location=6) out vec2 climate;
layout(location=7) flat out uint surface;

void main() {
    vec3 position=inPosition;
    vec3 world=inPosition+frame.chunkOrigin.xyz;
    materialPosition=world;
    float encodedFace=inFace>=64.0?inFace-64.0:inFace;
    float surfaceFace=encodedFace>=32.0?encodedFace-32.0:
        encodedFace>=16.0?encodedFace-16.0:encodedFace;
    if(surfaceFace>5.5){
        float rootWeight=clamp(inTileCoord.y,0.0,1.0);
        vec2 stable=world.xz+environment.materialOriginFraction.xz+
            vec2(environment.materialOrigin.xz&uvec2(4095u));
        vec2 phase=stable*(6.28318530718/4096.0);
        vec2 wind=vec2(sin(environment.weatherParams.x*1.18+dot(phase,vec2(280.0,463.0))),
            cos(environment.weatherParams.x*0.91+dot(phase,vec2(384.0,634.0))));
        float enhancedWind=1.0+environment.visualParams.x*0.65;
        position.xz+=wind*rootWeight*(0.026+environment.weatherParams.y*0.048)*
            enhancedWind;
        world=position+frame.chunkOrigin.xyz;
    }
    gl_Position=frame.modelViewProjection*vec4(position,1.0);
    lighting=inLighting;
    // SurfaceClimate::encode stores only opaque natural faces in this range.
    uint data=uint(max(0.0,-inLighting.w));
    surface=data&32767u;
    climate=vec2(float((data>>15)&31u)/15.0-1.0,float(data>>20)/7.0-1.0);
    if(surface!=0u) lighting.w=1.0;
    tileUv=inTileCoord.xy;
    tile=inTileCoord.z;
    face=inFace;
    worldPosition=world;
}
