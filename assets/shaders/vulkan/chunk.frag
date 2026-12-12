#version 450
#extension GL_GOOGLE_include_directive : require
#include "daylight.glsl"

layout(location=0) in vec4 lighting;
layout(location=1) in vec2 tileUv;
layout(location=2) flat in float tile;
layout(location=3) flat in float face;
layout(location=4) in vec3 worldPosition;
layout(location=5) in vec3 materialPosition;
layout(push_constant) uniform FrameUniforms {
    mat4 modelViewProjection;
    vec4 atlasAndLighting;
    vec4 chunkOrigin;
    vec4 tint;
    vec4 lodWorldOrigin;
} frame;
layout(set=0,binding=0) uniform sampler2D blockAtlas;
layout(set=0,binding=1) uniform sampler2D normalAtlas;
layout(set=0,binding=2) uniform sampler2D propertyAtlas;
struct MaterialSequence { uvec4 parameters; uint slots[64]; };
layout(std430,set=0,binding=3) readonly buffer MaterialSequences { MaterialSequence sequences[]; };
#define LIGHT_SET 1
#include "scene_light.glsl"
layout(location=0) out vec4 outColor;
layout(location=1) out vec4 outSurface;
layout(location=2) out vec4 outGiSurface;
layout(location=3) out float opaqueDistance;

vec2 encodeNormal(vec3 n){
    n/=abs(n.x)+abs(n.y)+abs(n.z);
    vec2 encoded=n.xy;
    if(n.z<0.0)encoded=(1.0-abs(encoded.yx))*sign(encoded.xy);
    return encoded*0.5+0.5;
}

vec3 faceNormal(float value) {
    if(value<0.5)return vec3(0.0,1.0,0.0);
    if(value<1.5)return vec3(0.0,-1.0,0.0);
    if(value<2.5)return vec3(0.0,0.0,-1.0);
    if(value<3.5)return vec3(0.0,0.0,1.0);
    if(value<4.5)return vec3(1.0,0.0,0.0);
    if(value<5.5)return vec3(-1.0,0.0,0.0);
    return vec3(0.0,0.55,0.0);
}

vec3 detailNormal(vec3 baseNormal,vec3 tangentNormal,float strength) {
    vec3 tangent = abs(baseNormal.y) > 0.5 ? vec3(1.0, 0.0, 0.0) :
                   abs(baseNormal.x) > 0.5 ? vec3(0.0, 0.0, 1.0) :
                                             vec3(1.0, 0.0, 0.0);
    vec3 bitangent = normalize(cross(baseNormal, tangent));
    tangentNormal.xy*=strength;
    tangentNormal=normalize(tangentNormal);
    return normalize(tangent*tangentNormal.x+bitangent*tangentNormal.y+
        normalize(baseNormal)*tangentNormal.z);
}

float valueNoise(vec2 point) {
    vec2 cell = floor(point);
    vec2 local = fract(point);
    local = local * local * (3.0 - 2.0 * local);
    vec2 hash = fract(sin(vec2(dot(cell, vec2(127.1, 311.7)),
        dot(cell + vec2(1.0), vec2(269.5, 183.3)))) * 43758.5453);
    float a = hash.x;
    float d = hash.y;
    float b = fract(sin(dot(cell + vec2(1.0, 0.0),
        vec2(127.1, 311.7))) * 43758.5453);
    float c = fract(sin(dot(cell + vec2(0.0, 1.0),
        vec2(127.1, 311.7))) * 43758.5453);
    return mix(mix(a, b, local.x), mix(c, d, local.x), local.y);
}

void main() {
    // The minimum distance can legitimately be zero when the near render
    // distance is two chunks, so identify LOD draws by their positive outer
    // boundary instead of using the minimum as an implicit flag.
    bool isLod=frame.chunkOrigin.w>0.0;
    if(isLod){
        float lodDistance=length(worldPosition.xz);
        float inner=frame.atlasAndLighting.w;
        float outer=frame.chunkOrigin.w;
        float innerDistance=lodDistance;
        float outerDistance=lodDistance;
        // A radial cut can pass through two unequal-height LOD cells and
        // leave a horizontal strip with no connecting wall. Both levels use
        // the coarser tile grid at their shared boundary, so the cut follows
        // tile edges where the mesh has solid side faces.
        if(frame.lodWorldOrigin.y>0.0||frame.lodWorldOrigin.w>0.0){
            // The CPU supplies the exact grid phase. Reconstructing absolute
            // coordinates in float would lose whole blocks far from origin.
            float tileSize=frame.lodWorldOrigin.y>0.0
                ? frame.lodWorldOrigin.y:16.0;
            vec2 localPosition=clamp(worldPosition.xz-frame.chunkOrigin.xz-
                faceNormal(mod(face,16.0)).xz*0.25,
                vec2(0.001),vec2(tileSize-0.001));
            vec2 phasedPosition=localPosition+frame.lodWorldOrigin.xz;
            // A side face lies exactly on a tile edge. Classify it using the
            // owning tile's interior, including at negative world coordinates.
            if(frame.lodWorldOrigin.y>0.0){
                float grid=frame.lodWorldOrigin.y;
                vec2 tileCenter=frame.chunkOrigin.xz+
                    (floor(phasedPosition/grid)+0.5)*grid-frame.lodWorldOrigin.xz;
                innerDistance=length(tileCenter);
            }
            if(frame.lodWorldOrigin.w>0.0){
                float grid=frame.lodWorldOrigin.w;
                vec2 tileCenter=frame.chunkOrigin.xz+
                    (floor(phasedPosition/grid)+0.5)*grid-frame.lodWorldOrigin.xz;
                outerDistance=length(tileCenter);
            }
        }
        if(innerDistance<inner||outerDistance>=outer)discard;
        if(face>=64.0){
            vec2 neighborLocal=worldPosition.xz-frame.chunkOrigin.xz+
                faceNormal(mod(face,16.0)).xz*0.25;
            vec2 neighborPhased=neighborLocal+frame.lodWorldOrigin.xz;
            float neighborInner=length(frame.chunkOrigin.xz+neighborLocal);
            float neighborOuter=neighborInner;
            if(frame.lodWorldOrigin.y>0.0){
                float grid=frame.lodWorldOrigin.y;
                vec2 center=frame.chunkOrigin.xz+
                    (floor(neighborPhased/grid)+0.5)*grid-
                    frame.lodWorldOrigin.xz;
                neighborInner=length(center);
            }
            if(frame.lodWorldOrigin.w>0.0){
                float grid=frame.lodWorldOrigin.w;
                vec2 center=frame.chunkOrigin.xz+
                    (floor(neighborPhased/grid)+0.5)*grid-
                    frame.lodWorldOrigin.xz;
                neighborOuter=length(center);
            }
            if(neighborInner>=inner&&neighborOuter<outer)discard;
        }
    }
    int tileCount=max(int(frame.atlasAndLighting.x+0.5),1);
    // `tile` stores flat-light data in its positive fractional bits. Decode
    // the material with integer row-major addressing: foliage slot 35 is the
    // first tile after the 35-wide atlas row boundary, immediately following
    // jungle-log slot 34.
    int slotIndex=max(int(floor(tile)),0);
    float slot=float(slotIndex);
    int physicalSlot=slotIndex;
    if(slotIndex<sequences.length()&&sequences[slotIndex].parameters.x>0u){
        uvec4 p=sequences[slotIndex].parameters;
        float encoded=face>=64.0?face-64.0:face;
        float direction=encoded>=32.0?encoded-32.0:encoded>=16.0?encoded-16.0:encoded;
        uint variant=0u;
        if(p.x>1u&&direction<5.5){
            ivec3 cell=ivec3(floor(materialPosition+environment.materialOriginFraction.xyz-faceNormal(direction)*0.001));
            uint h=p.w;
            h=(h^(uint(cell.x)+environment.materialOrigin.x))*16777619u;h=(h^(uint(cell.y)+environment.materialOrigin.y))*16777619u;
            h=(h^(uint(cell.z)+environment.materialOrigin.z))*16777619u;h=(h^uint(direction))*16777619u;
            h^=h>>16;h*=2246822519u;h^=h>>13;
            variant=h%p.x;
        }
        uint animationFrame=uint(floor(mod(max(environment.weatherParams.x,0.0)*float(p.z)/1000.0,float(p.y))));
        physicalSlot=int(sequences[slotIndex].slots[variant*p.y+animationFrame]);
    }
    ivec2 tileOrigin=ivec2(physicalSlot%tileCount,physicalSlot/tileCount);
    float tiles=float(tileCount);
    vec2 origin=vec2(tileOrigin);
    vec2 localPixel=mix(vec2(0.5),vec2(15.5),fract(tileUv));
    vec2 uv=(origin+localPixel/16.0)/tiles;
    vec2 dx=dFdx(tileUv)*(15.0/16.0)/tiles;
    vec2 dy=dFdy(tileUv)*(15.0/16.0)/tiles;
    vec4 texel=textureGrad(blockAtlas,uv,dx,dy);
    float encodedFace=face>=64.0?face-64.0:face;
    bool alwaysCutoutLeaf=encodedFace>=32.0;
    bool leafSurface=encodedFace>=16.0;
    float surfaceFace=alwaysCutoutLeaf?encodedFace-32.0:
        leafSurface?encodedFace-16.0:encodedFace;
    // Low quality sets materialParams.w to zero. Keep this branch uniform for
    // the whole draw so mobile GPUs can skip two texture fetches and all
    // tangent-space/specular work instead of merely multiplying it away.
    bool materialDetail=environment.materialParams.w>0.001;
    vec3 tangentNormal=vec3(0.0,0.0,1.0);
    vec4 properties=vec4(0.82,0.0,0.0,1.0);
    if(materialDetail){
        tangentNormal=textureGrad(normalAtlas,uv,dx,dy).xyz*2.0-1.0;
        properties=textureGrad(propertyAtlas,uv,dx,dy);
    }
    texel.a*=lighting.w;
    if(leafSurface&&!alwaysCutoutLeaf&&environment.shadowOptions.w<0.5&&
       texel.a<frame.atlasAndLighting.z){
        // Closed gaps represent the shaded interior behind the leaf clusters.
        // The atlas is sRGB: this factor operates on linear light, preserving
        // each species' hue while separating the fill from the visible leaves.
        texel.rgb=textureLod(blockAtlas,uv,4.0).rgb*0.55;
        texel.a=1.0;
    }
    if(texel.a<frame.atlasAndLighting.z)discard;
    float packed=floor(fract(tile)*512.0+0.5);
    vec2 flatLight=vec2(floor(packed/16.0),mod(packed,16.0))/15.0;
    vec2 light=mix(flatLight,lighting.yz,frame.atlasAndLighting.y);
    float aoWeight=frame.atlasAndLighting.y*environment.weatherParams.z;
    float ao=mix(1.0,mix(0.42,1.0,clamp(lighting.x,0.0,1.0)),aoWeight);
    float skyLight=pow(clamp(light.x,0.0,1.0),1.20);
    vec2 stableXZ=worldPosition.xz+environment.materialOriginFraction.xz+
        vec2(environment.materialOrigin.xz&uvec2(4095u));
    bool isLava=abs(slot-environment.materialParams.x)<0.25;
    bool isWater=abs(slot-environment.materialParams.y)<0.25;
    vec3 geometricNormal=faceNormal(surfaceFace);
    float detailStrength=surfaceFace>5.5?0.30:isWater?0.0:isLava?0.46:
        mix(0.90,0.42,smoothstep(0.75,0.98,properties.r));
    vec3 normal=detailNormal(geometricNormal,tangentNormal,
                             detailStrength*environment.materialParams.w);
    // Integer harmonics keep phases continuous at floating-origin wraps.
    vec2 phase=stableXZ*(6.28318530718/4096.0);
    if(isWater&&surfaceFace<0.5){
        float time=environment.weatherParams.x;
        vec2 wave=vec2(sin(phase.x*469.0+time*1.35)+
                       sin(phase.y*854.0-time*0.84),
                       cos(phase.y*437.0-time*1.08)+
                       cos(phase.x*763.0+time*0.73));
        float motion=environment.visualParams.x;
        if(motion>0.001){
            wave+=vec2(
                sin(phase.x*1415.0-time*1.91)+
                cos(phase.y*1584.0+time*1.37),
                cos(phase.y*1362.0+time*1.63)+
                sin(phase.x*1767.0-time*1.12))*0.34*motion;
            float rainRipple=sin((phase.x+phase.y)*3455.0+time*8.0)*
                environment.weatherParams.y*motion;
            wave+=vec2(rainRipple,-rainRipple)*0.24;
        }
        normal=normalize(geometricNormal+vec3(wave.x,0.0,wave.y)*
            (0.025+0.006*motion)*mix(1.0,0.38,smoothstep(12.0,56.0,length(worldPosition-environment.cameraPosition.xyz))));
    }else if(leafSurface&&environment.visualParams.x>0.001){
        float leafWave=sin(environment.weatherParams.x*1.07+
            dot(phase,vec2(398.0,541.0)));
        normal=normalize(normal+vec3(leafWave,0.0,-leafWave)*
            0.026*environment.visualParams.x);
    }
    vec3 sun=normalize(environment.lightDirection.xyz);
    vec3 direct=environment.directColorIntensity.rgb*environment.directColorIntensity.a;
    vec3 ambient=environment.ambientColorIntensity.rgb*environment.ambientColorIntensity.a;
    float topSurface=max(geometricNormal.y,0.0);
    float wetness=environment.weatherParams.y*skyLight*topSurface;
    float visibility=shadowVisibility(worldPosition,geometricNormal);
    bool plant=surfaceFace>5.5;
    vec3 illumination=surfaceLight(normal,sun,direct,ambient,light,visibility,ao,
        environment.lightDirection.w,leafSurface?0.27:plant?0.18:0.0);
    vec3 highlight=vec3(0.0);
    if(isLava||properties.b>0.01){
        float emission=max(properties.b,isLava?1.0:0.0);
        if(isLava&&environment.visualParams.x>0.001)
            emission*=1.0+(0.08+0.04*sin(worldPosition.x*0.73+worldPosition.z*0.61))*
                sin(environment.weatherParams.x*1.45+worldPosition.y*0.37)*
                environment.visualParams.x;
        vec3 emissionTint=isLava?vec3(2.15,0.72,0.16):
            texel.rgb/max(max(texel.r,texel.g),max(texel.b,0.001))*1.65;
        illumination=max(illumination,emissionTint*emission);
    }

    float roughness=isWater?0.08:mix(properties.r,0.82,step(5.5,surfaceFace));
    if(wetness>0.001&&!isWater){
        float pool=smoothstep(0.58,0.76,valueNoise(stableXZ*0.075+vec2(17.0,31.0)));
        roughness=mix(roughness,0.16,wetness*(0.48+pool*0.44));
    }
    vec3 viewDir=normalize(environment.cameraPosition.xyz-worldPosition);
    float noL=max(dot(normal,sun),0.0);
    if(materialDetail&&!plant&&noL>0.0){
        vec3 halfDir=normalize(viewDir+sun);
        float noV=clamp(dot(normal,viewDir),0.001,1.0);
        float noH=clamp(dot(normal,halfDir),0.0,1.0);
        float voH=clamp(dot(viewDir,halfDir),0.0,1.0);
        float alpha=max(roughness*roughness,0.042);
        float a2=alpha*alpha;
        float den=noH*noH*(a2-1.0)+1.0;
        float distribution=a2/(3.14159265*den*den);
        float k=(roughness+1.0)*(roughness+1.0)*0.125;
        float geometry=noL/(4.0*mix(noV,1.0,k)*mix(noL,1.0,k));
        vec3 f0=mix(vec3(isWater?0.020:0.034),texel.rgb,properties.g);
        vec3 f=mix(f0,vec3(1.0),pow(1.0-voH,5.0));
        highlight=direct*skyLight*visibility*min(f*distribution*geometry,vec3(isWater?4.0:1.1));
    }

    vec3 albedo=texel.rgb*mix(1.0,0.78,wetness);
    if(isWater)albedo=mix(albedo,vec3(0.055,0.26,0.34),0.16);
    vec3 color=albedo*frame.tint.rgb*illumination+highlight;
    float distanceToCamera=length(worldPosition-environment.cameraPosition.xyz);
    float outside=environment.lightDirection.w>0.0?1.0:skyLight;
    vec3 localFog=mix(ambient*0.34,environment.fogColorDistance.rgb,outside);
    color=airPerspective(color,localFog,distanceToCamera,environment.materialParams.z,
        environment.fogColorDistance.w,environment.weatherParams.y,outside);
    opaqueDistance=distanceToCamera;
    float opacity=texel.a*frame.tint.a;
    if(isWater){
        float grazing=pow(1.0-clamp(abs(dot(viewDir,normal)),0.0,1.0),5.0);
        if(environment.horizon.w>0.5&&!isLod){
            opacity=surfaceFace<0.5?0.075:0.20;
            color+=highlight*3.0;
        }else{
            opacity=mix(opacity*0.74,0.84,grazing);
            color=mix(color,environment.fogColorDistance.rgb,skyLight*grazing);
        }
    }
    outColor=vec4(color,opacity);
    float signedDistance=isWater?-distanceToCamera:distanceToCamera;
    float emissiveMarker=(isLava||properties.b>0.01)?2.0:0.0;
    float surfaceCoverage=isWater?1.0:
        step(0.995,texel.a*frame.tint.a);
    outSurface=vec4(encodeNormal(normal),signedDistance,
        surfaceCoverage>0.5?(isWater?1.0:
            clamp(roughness,0.0,1.0)+emissiveMarker):0.0);
    outGiSurface=vec4(albedo*frame.tint.rgb,
        emissiveMarker>0.0?1.0:0.0);
}
