#version 450
#extension GL_GOOGLE_include_directive : require

layout(set=0,binding=0) uniform sampler2D sceneColor;
layout(set=0,binding=1) uniform sampler2D bloomHalf;
layout(set=0,binding=2) uniform sampler2D bloomQuarter;
layout(set=0,binding=3) uniform sampler2D bloomEighth;
layout(set=0,binding=4) uniform sampler2D bloomSixteenth;
layout(set=0,binding=5) uniform sampler2D surfaceData;
layout(set=0,binding=6) uniform sampler2D screenEffects;
layout(set=0,binding=7) uniform sampler2D opaqueDepth;
#define LIGHT_SET 1
#include "scene_light.glsl"
layout(location=0) in vec2 vUv;
layout(location=0) out vec4 outColor;

layout(push_constant) uniform PostConstants {
    vec4 exposureBloom;
    vec4 effects;
    vec4 texelTime;
    vec4 environment;
    vec4 celestial;
    vec4 gradeScreen;
    vec4 reflection;
    vec4 sunScreen;
} post;

float neutralBlack(float x){
    return x<0.08?x-6.25*x*x:0.04;
}

vec3 pbrNeutral(vec3 color,float bounceBlack){
    const float startCompression=0.8-0.04;
    const float desaturation=0.10;
    float x=min(color.r,min(color.g,color.b));
    // The toe subtracts nearly all neutral light below 0.08. Measure part
    // of that offset on the base layer so local bounce survives in shade.
    float offset=mix(neutralBlack(x),neutralBlack(max(x-bounceBlack,0.0)),0.72);
    color-=offset;
    float peak=max(color.r,max(color.g,color.b));
    if(peak<startCompression)return max(color,vec3(0.0));
    float newPeak=1.0-(1.0-startCompression)*(1.0-startCompression)/
        (peak+1.0-2.0*startCompression);
    color*=newPeak/peak;
    float amount=1.0-1.0/(desaturation*(peak-newPeak)+1.0);
    return mix(color,vec3(newPeak),amount);
}

vec3 brightSample(vec2 uv){
    vec3 color=texture(sceneColor,clamp(uv,vec2(0.0),vec2(1.0))).rgb;
    float peak=max(color.r,max(color.g,color.b));
    float weight=smoothstep(0.78,1.35,peak);
    return color*weight;
}

vec3 softBloom(sampler2D image,vec2 uv,float radius){
    vec2 texel=post.texelTime.xy*radius;
    return texture(image,uv).rgb*0.40+
        (texture(image,uv+vec2(texel.x,0.0)).rgb+
         texture(image,uv-vec2(texel.x,0.0)).rgb+
         texture(image,uv+vec2(0.0,texel.y)).rgb+
         texture(image,uv-vec2(0.0,texel.y)).rgb)*0.15;
}

vec3 decodeNormal(vec2 encoded){
    vec2 f=encoded*2.0-1.0;
    vec3 n=vec3(f,1.0-abs(f.x)-abs(f.y));
    if(n.z<0.0)n.xy=(1.0-abs(n.yx))*sign(n.xy);
    return normalize(n);
}

#include "screen_effect_common.glsl"
#include "gi_surface_filter.glsl"

vec4 guidedGi(vec2 uv,vec4 surface){
    if(!giReceiver(surface))return vec4(0,0,0,1);
    ivec2 size=textureSize(screenEffects,0);
    vec2 pixel=uv*vec2(size)-0.5;
    ivec2 base=ivec2(floor(pixel));
    vec2 fraction=fract(pixel);
    vec4 sum=vec4(0);
    float accepted=0.0;
    for(int y=0;y<2;++y)for(int x=0;x<2;++x){
        ivec2 tap=base+ivec2(x,y);
        if(any(lessThan(tap,ivec2(0)))||any(greaterThanEqual(tap,size)))continue;
        vec4 guide=texelFetch(surfaceData,giSurfacePixel(tap,size),0);
        vec2 spatial=mix(vec2(1)-fraction,fraction,vec2(x,y));
        float w=spatial.x*spatial.y*giSurfaceWeight(surface,guide,surface.z,0.008);
        sum+=texelFetch(screenEffects,tap,0)*w;
        accepted+=w;
    }
    return accepted>0.0001?sum/accepted:vec4(0,0,0,1);
}

vec3 waterSky(vec3 ray){
    float t=smoothstep(-0.08,0.72,ray.y);
    return mix(environment.horizon.rgb,environment.zenith.rgb,t)*0.76;
}

bool projectRay(vec3 point,out vec2 uv){
    vec4 clip=environment.vp*vec4(point,1.0);
    if(clip.w<=0.0)return false;
    uv=clip.xy*(0.5/clip.w)+0.5;
    return all(greaterThan(uv,vec2(0.001)))&&all(lessThan(uv,vec2(0.999)));
}

// Never filter the signed water tag with positive distances on land.
float surfaceDistance(vec2 uv){
    ivec2 size=textureSize(surfaceData,0);
    return texelFetch(surfaceData,clamp(ivec2(uv*vec2(size)),ivec2(0),size-1),0).z;
}

vec3 reflectWater(vec3 p,vec3 ray,vec3 sky){
    int steps=int(post.reflection.x);
    float previous=0.0;
    for(int i=1;i<=steps;++i){
        float t=float(i)/float(steps);
        float travel=0.12+t*t*post.reflection.z;
        vec3 point=p+ray*travel;
        vec2 uv;
        if(!projectRay(point,uv))break;
        float hit=surfaceDistance(uv);
        if(hit>0.01&&length(point-environment.cameraPosition.xyz)>=hit){
            float low=previous,high=travel;
            for(int j=0;j<int(post.reflection.y);++j){
                float mid=(low+high)*0.5;
                vec3 q=p+ray*mid;
                vec2 probe;
                if(!projectRay(q,probe))break;
                float depth=surfaceDistance(probe);
                if(depth>0.01&&length(q-environment.cameraPosition.xyz)>=depth){
                    high=mid;
                    uv=probe;
                    hit=depth;
                }else low=mid;
            }
            float error=length(p+ray*high-environment.cameraPosition.xyz)-hit;
            float edge=min(min(uv.x,uv.y),min(1.0-uv.x,1.0-uv.y));
            float weight=0.80*smoothstep(0.0,0.065,edge)*(1.0-t*t)*
                (1.0-smoothstep(0.28,1.25+0.02*travel,error));
            return mix(sky,textureLod(sceneColor,uv,0).rgb,weight);
        }
        previous=travel;
    }
    return sky;
}

vec3 shadeWater(vec3 hdr,vec4 surface){
    vec4 farPoint=environment.inverseVP*vec4(vUv*2.0-1.0,1.0,1.0);
    vec3 ray=normalize(farPoint.xyz/farPoint.w-environment.cameraPosition.xyz);
    // Inverse of the water-only encoding in chunk.frag. Never interpolate
    // the bands. A mixed edge has no reliable normal or optical path.
    float shade=floor(surface.x*0.5+0.25);
    surface.x-=shade*2.0;
    if(surface.x<0.0||surface.x>1.0)return hdr;
    float openSky=smoothstep(0.0,0.93,1.0-shade/15.0);
    vec3 n=decodeNormal(surface.xy);
    if(dot(n,ray)>0.0)n=-n;
    vec3 position=environment.cameraPosition.xyz-ray*surface.z;
    vec3 reflected=reflect(ray,n);
    vec3 sky=waterSky(reflected);
    float fresnel=0.021+0.979*pow(1.0-clamp(-dot(ray,n),0.0,1.0),5.0);
    if(environment.horizon.w<0.5)return mix(hdr,sky,openSky*fresnel*post.reflection.w);
    // Include the texel itself and the footprint toward the top-left.
    // At an open edge an MSAA resolve against zero can also look like a
    // plausible *shallow* bed. Use the deep limit when the footprint meets sky.
    vec4 beds=textureGather(opaqueDepth,vUv-0.25*post.texelTime.xy);
    float bed=beds.y;
    // Partial MSAA coverage can resolve a deep bed against zero (sky).
    // The resulting bed in front of the water is not a zero-length path.
    bool validBed=bed+surface.z>=0.0 && min(min(beds.x,beds.w),beds.z)>0.0;
    float path=validBed?min(bed+surface.z,48.0):48.0;
    // Project the ripple slope into the current camera, including camera yaw.
    vec2 slope=(environment.vp*vec4(n.x,0.0,n.z,0.0)).xy;
    vec2 offset=slope*min(0.036,path*0.009)*abs(n.y);
    vec2 sampleUv=clamp(vUv+offset,vec2(0.001),vec2(0.999));
    float neighbor=surfaceDistance(sampleUv);
    float bottom=textureLod(opaqueDepth,sampleUv,0).r;
    if(validBed&&neighbor<0.0&&abs(neighbor-surface.z)<0.6&&bottom+neighbor>0.02&&abs(bottom-bed)<2.0)
        hdr=textureLod(sceneColor,sampleUv,0).rgb;
    // The block-light field already attenuates incident daylight in water.
    // Only account for the return path here.
    vec3 transmission=exp(-path*vec3(0.143,0.068,0.046));
    float light=clamp(environment.ambientColorIntensity.w+environment.directColorIntensity.w*
        max(environment.lightDirection.y,0.0)*0.25,0.0,1.0);
    // Reflection and volume illumination depend on light at the interface,
    // even when no direct sky reaches the bed.
    vec3 scatter=vec3(0.022,0.152,0.201)*light*openSky;
    scatter+=hdr*0.14*(1.0-openSky);
    // At the streaming horizon, converge to the same air colour as the bed.
    float farRange=environment.fogColorDistance.w;
    scatter=mix(scatter,environment.fogColorDistance.rgb,
        openSky*smoothstep(farRange*0.55,farRange,-surface.z));
    // A missing bed is open water, not a view of the sky through a
    // twelve-block slab. Let long paths converge to this same limit.
    transmission*=1.0-smoothstep(24.0,48.0,path);
    vec3 through=mix(scatter,hdr,transmission);
    vec3 reflection=reflectWater(position+n*0.04,reflected,sky*openSky);
    return mix(through,reflection,min(0.96,fresnel*post.reflection.w));
}

void main(){
    vec2 uv=vUv;
    float underwater=post.effects.x;
    if(underwater>0.001){
        vec2 wave=vec2(sin(uv.y*48.0+post.texelTime.z*1.7),
                       cos(uv.x*41.0-post.texelTime.z*1.3));
        uv+=wave*post.texelTime.xy*2.2*underwater;
    }
    vec3 hdr=texture(sceneColor,clamp(uv,vec2(0.0),vec2(1.0))).rgb;
    ivec2 surfaceSize=textureSize(surfaceData,0);
    ivec2 pixel=clamp(ivec2(vUv*vec2(surfaceSize)),ivec2(0),surfaceSize-1);
    vec4 surface=texelFetch(surfaceData,pixel,0);
    if(post.effects.w>0.001&&post.reflection.w>0.001&&surface.z< -0.01&&underwater<0.01){
        // After the LOD clear, uncovered MSAA samples contain zero in every
        // channel. Recover the interface before decoding its normal and depth.
        // Over opaque land alpha contains roughness, not water coverage.
        float coverage=1.0;
        if(surface.w>0.0&&surface.w<1.0&&environment.horizon.w>0.5&&
           texelFetch(opaqueDepth,pixel,0).r==0.0){
            coverage=surface.w;
            surface.xyz/=coverage;
        }
        hdr=mix(hdr,shadeWater(hdr,surface),coverage);
    }
    float bounceBlack=0.0;
    if(abs(post.gradeScreen.w)>0.5){
        vec4 screen=post.gradeScreen.w<0.0?guidedGi(vUv,surface):texture(screenEffects,vUv);
        if(post.gradeScreen.w<0.0){
            if(surface.z>0.01&&surface.w<1.9)
                hdr*=mix(1.0,screen.a,0.82*post.exposureBloom.w);
            // Sunlit receivers already include a hemispherical bounce estimate.
            // Limit overlap there without suppressing the same source in shade.
            float bright=smoothstep(0.12,0.50,dot(hdr,vec3(.2126,.7152,.0722)));
            vec3 bounce=screen.rgb*(1.0-0.56*bright);
            bounceBlack=min(bounce.r,min(bounce.g,bounce.b))*post.exposureBloom.x;
            hdr+=bounce;
            // Keep shafts out of irradiance history; moving sun/occlusion must
            // not accumulate as indirect light on the receiver surface.
            float shafts=screenShafts()*(1.0-post.environment.x*0.62);
            hdr+=environment.directColorIntensity.rgb*environment.directColorIntensity.a*shafts*0.15*post.sunScreen.w;
        }else{
            if(surface.z>0.01&&surface.w<1.9)
                hdr*=mix(1.0,screen.r,0.82*post.exposureBloom.w);
            float shafts=screen.g*(1.0-post.environment.x*0.62);
            hdr+=environment.directColorIntensity.rgb*environment.directColorIntensity.a*shafts*0.15*post.sunScreen.w;
        }
    }
    float bloomStrength=post.exposureBloom.y;
    int bloomLevels=int(post.texelTime.w+0.5);
    if(post.effects.w>0.001&&bloomLevels>0){
        vec3 bloom=softBloom(bloomHalf,vUv,1.0)*0.45;
        if(bloomLevels>1)bloom+=softBloom(bloomQuarter,vUv,2.0)*0.30;
        if(bloomLevels>2)bloom+=softBloom(bloomEighth,vUv,4.0)*0.17;
        if(bloomLevels>3)bloom+=softBloom(bloomSixteenth,vUv,8.0)*0.08;
        hdr+=bloom*bloomStrength;
    }else if(bloomStrength>0.0){
        vec2 texel=post.texelTime.xy*post.exposureBloom.z;
        vec3 bloom=brightSample(uv)*0.18;
        const vec2 directions[12]=vec2[12](
            vec2(1,0),vec2(-1,0),vec2(0,1),vec2(0,-1),
            vec2(.707,.707),vec2(-.707,.707),vec2(.707,-.707),vec2(-.707,-.707),
            vec2(2,0),vec2(-2,0),vec2(0,2),vec2(0,-2));
        int taps=int(post.exposureBloom.w+0.5);
        for(int i=0;i<12;++i)if(i<taps)
            bloom+=brightSample(uv+directions[i]*texel)/(float(taps)+5.0);
        hdr+=bloom*bloomStrength;
    }
    vec3 color=hdr*post.exposureBloom.x;
    if(underwater>0.001){
        float edge=1.0-smoothstep(0.28,0.72,length(vUv-0.5));
        vec3 waterTint=vec3(0.055,0.31,0.42);
        color=mix(color,waterTint*(0.55+dot(color,vec3(.2126,.7152,.0722))),
                  underwater*(0.30+0.22*(1.0-edge)));
    }
    float hurt=post.effects.y;
    if(hurt>0.001){
        float edge=smoothstep(0.24,0.72,length(vUv-0.5));
        color=mix(color,vec3(max(color.r,0.28),color.g*0.72,color.b*0.72),
                  edge*hurt*0.32);
    }
    // Rain slightly compresses saturation without tinting UI, which is drawn
    // after this pass.
    float luminance=dot(color,vec3(.2126,.7152,.0722));
    color=mix(color,vec3(luminance),post.environment.x*0.06);
    // The legacy path uses exposureBloom.z for the filter radius.
    float enhanced=post.effects.w*post.exposureBloom.z;
    color*=mix(vec3(1.0),post.gradeScreen.rgb,post.celestial.w);
    color=pbrNeutral(max(color,vec3(0.0)),bounceBlack);
    if(enhanced>0.001){
        float edge=smoothstep(0.34,0.76,length(vUv-0.5));
        float feedback=max(underwater,hurt);
        color*=1.0-edge*0.05*enhanced*(1.0-feedback);
    }
    if(post.effects.z>0.5)color=pow(color,vec3(1.0/2.2));
    outColor=vec4(color,1.0);
}
