#version 450

layout(location=0) in vec2 vNdc;
layout(location=0) out vec4 outColor;

layout(set=0,binding=0) uniform SkyUniforms {
    mat4 inverseViewProjection;
    vec4 cameraPosition;
    vec4 sunDirection;
    vec4 moonDirection;
    vec4 zenithColor;
    vec4 horizonColor;
    vec4 weather;
    vec4 options;
    vec4 layers[12];
} sky;

float hash31(vec3 p){p=fract(p*0.1031);p+=dot(p,p.yzx+33.33);return fract((p.x+p.y)*p.z);}
float cloudNoise(vec2 p){
    vec2 cell=floor(p),f=fract(p);f=f*f*(3.0-2.0*f);
    float a=hash31(vec3(cell,17.0));
    float b=hash31(vec3(cell+vec2(1,0),17.0));
    float c=hash31(vec3(cell+vec2(0,1),17.0));
    float d=hash31(vec3(cell+vec2(1),17.0));
    return mix(mix(a,b,f.x),mix(c,d,f.x),f.y);
}
vec2 cubeSkyUv(vec3 direction,out float face){
    vec3 magnitude=abs(direction);
    if(magnitude.x>=magnitude.y&&magnitude.x>=magnitude.z){
        face=direction.x>=0.0?0.0:1.0;
        return vec2(direction.z,direction.y)/magnitude.x;
    }
    if(magnitude.y>=magnitude.z){
        face=direction.y>=0.0?2.0:3.0;
        return vec2(direction.x,direction.z)/magnitude.y;
    }
    face=direction.z>=0.0?4.0:5.0;
    return vec2(direction.x,direction.y)/magnitude.z;
}
vec3 starTemperature(float seed){
    vec3 warm=vec3(1.0,0.76,0.58),neutral=vec3(0.92,0.95,1.0),blue=vec3(0.60,0.73,1.0);
    return seed<0.48?mix(warm,neutral,smoothstep(0.08,0.48,seed)):
        mix(neutral,blue,smoothstep(0.58,0.96,seed));
}
vec3 starLayer(vec2 skyUv,float face,float density,float threshold,
               float radiusScale,float time){
    vec2 coordinate=(skyUv*0.5+0.5)*density;
    vec2 cell=floor(coordinate),local=fract(coordinate);
    vec3 identity=vec3(cell,face*137.0+density);
    float visible=step(threshold,hash31(identity));
    vec2 offset=vec2(hash31(identity+vec3(19.1,7.7,3.4)),
                     hash31(identity+vec3(3.8,29.3,11.2)));
    offset=0.16+offset*0.68;
    float character=hash31(identity+vec3(41.7,13.5,23.9));
    float distanceToStar=length(local-offset);
    float radius=mix(0.045,0.095,character*character)*radiusScale;
    float antialias=max(fwidth(distanceToStar),0.006);
    float disc=1.0-smoothstep(radius-antialias,radius+antialias,distanceToStar);
    float core=1.0-smoothstep(0.0,radius*0.34,distanceToStar);
    float brightness=mix(0.42,1.18,character);
    float phase=hash31(identity+vec3(61.2,5.4,37.8));
    float twinkle=0.91+0.09*sin(time*mix(0.45,0.82,phase)+phase*6.2831853);
    return starTemperature(hash31(identity+vec3(5.2,71.4,17.6)))*
        (disc+core*0.42)*brightness*twinkle*visible;
}
void main(){
    vec4 farPoint=sky.inverseViewProjection*vec4(vNdc,1.0,1.0);
    vec3 ray=normalize(farPoint.xyz/farPoint.w-sky.cameraPosition.xyz);
    uint skyFlags=uint(sky.options.y+0.5);
    float daylight=clamp(sky.zenithColor.a,0.0,1.0);
    float height=smoothstep(-0.08,0.72,ray.y);
    vec3 color=mix(sky.horizonColor.rgb,sky.zenithColor.rgb,height);
    float celestial=1.0-sky.weather.y;
    float altitude=smoothstep(-0.05,0.55,sky.sunDirection.y);
    vec3 sunlight=mix(vec3(1.0,0.62,0.31),vec3(1.0,0.97,0.90),altitude);
    float enhanced=sky.options.w;
    if(enhanced>0.001&&(skyFlags&1u)==0u){
        float mu=dot(ray,normalize(sky.sunDirection.xyz));
        float rayleigh=0.75*(1.0+mu*mu);
        float g=0.76;
        float mie=(1.0-g*g)/pow(max(1.0+g*g-2.0*g*mu,0.025),1.5);
        float airMass=1.0/max(ray.y+0.12,0.10);
        vec3 extinction=exp(-airMass*vec3(0.055,0.105,0.205));
        vec3 scatter=(vec3(0.16,0.32,0.72)*rayleigh*0.11+
            sunlight*mie*0.007)*celestial;
        float dusk=1.0-smoothstep(0.04,0.46,abs(sky.sunDirection.y));
        scatter+=vec3(1.0,0.23,0.055)*dusk*
            pow(max(1.0-abs(ray.y),0.0),5.0)*0.17*celestial;
        color=mix(color,color*mix(vec3(1.0),extinction,0.3+0.7*height)+scatter,enhanced*0.58);
    }
    float sun=smoothstep(1.0-0.00085*max(0.0001,sky.sunDirection.w*sky.sunDirection.w),1.0-0.00028*max(0.0001,sky.sunDirection.w*sky.sunDirection.w),dot(ray,sky.sunDirection.xyz))*celestial*step(0.0001,sky.sunDirection.w);
    float sunGlow=pow(max(dot(ray,sky.sunDirection.xyz),0.0),96.0)*step(0.0001,sky.sunDirection.w);
    float forwardHaze=step(0.0001,sky.sunDirection.w)*pow(max(dot(ray,sky.sunDirection.xyz),0.0),8.0)*
        smoothstep(-0.10,0.24,sky.sunDirection.y);
    color+=sunlight*forwardHaze*0.046*celestial;
    color+=sunlight*sunGlow*0.22*celestial;
    color+=sunlight*3.1*sun;
    if(enhanced>0.001&&(skyFlags&1u)==0u){
        float lowSun=1.0-smoothstep(0.10,0.62,abs(sky.sunDirection.y));
        float broadGlow=pow(max(dot(ray,sky.sunDirection.xyz),0.0),3.5)*
            smoothstep(-0.08,0.24,ray.y)*celestial;
        float animatedHaze=0.92+0.08*sin(sky.weather.w*0.11+ray.x*4.0);
        color+=mix(vec3(1.0,0.75,0.42),vec3(0.54,0.72,1.0),
            1.0-daylight)*broadGlow*(0.035+0.055*lowSun)*
            enhanced*animatedHaze;
        color+=sunlight*sunGlow*0.10*enhanced*celestial;
    }
    float moon=smoothstep(1.0-0.00055*max(0.0001,sky.moonDirection.w*sky.moonDirection.w),1.0-0.00022*max(0.0001,sky.moonDirection.w*sky.moonDirection.w),dot(ray,sky.moonDirection.xyz))*celestial*step(0.0001,sky.moonDirection.w);
    float moonHalo=pow(max(dot(ray,sky.moonDirection.xyz),0.0),180.0)*celestial*sky.weather.x*step(0.0001,sky.moonDirection.w);
    color+=vec3(0.30,0.40,0.72)*moonHalo*0.14;
    color+=vec3(0.24,0.34,0.68)*moonHalo*0.10*enhanced;
    color=mix(color,vec3(0.72,0.80,1.0),moon*sky.weather.x);
    float clearNight=sky.weather.x*pow(max(celestial,0.0),1.7);
    // Uniform across the draw: starLayer uses screen-space derivatives.
    // Daylight and full cloud cover give both the stars and the band zero weight.
    if(clearNight!=0.0){
        float starFace=0.0;vec2 starUv=cubeSkyUv(ray,starFace);
        float horizonFade=smoothstep(-0.015,0.20,ray.y);
        float moonOcclusion=1.0-smoothstep(1.0-0.0035*max(.0001,sky.moonDirection.w*sky.moonDirection.w),1.0-0.00045*max(.0001,sky.moonDirection.w*sky.moonDirection.w),dot(ray,sky.moonDirection.xyz))*step(0.0001,sky.moonDirection.w);
        vec3 milkyNormal=normalize(vec3(0.28,0.91,-0.30));
        float latitude=abs(dot(ray,milkyNormal));
        float band=exp(-latitude*latitude*76.0);
        float textureValue=cloudNoise(starUv*7.5+vec2(starFace*17.3,starFace*9.1));
        textureValue*=0.55+0.45*cloudNoise(starUv*18.0+vec2(starFace*4.7,31.0));
        color+=mix(vec3(0.075,0.095,0.18),vec3(0.16,0.12,0.23),
            smoothstep(0.25,0.85,textureValue))*band*(0.035+textureValue*0.055)*
            clearNight*horizonFade;
        vec3 stars=starLayer(starUv,starFace,185.0,0.988,0.78,sky.weather.w);
        stars+=starLayer(starUv,starFace,96.0,0.966,1.0,sky.weather.w);
        stars+=starLayer(starUv,starFace,52.0,0.975,1.34,sky.weather.w)*1.18;
        color+=stars*clearNight*horizonFade*moonOcclusion;
    }
    if(sky.layers[0].w>0.0&&sky.options.x>0.5){
        vec2 seaUv=ray.xz/max(abs(ray.y),sky.layers[5].x)*sky.layers[0].x+
            vec2(sky.weather.w*sky.layers[0].y,sky.weather.w*sky.layers[0].z);
        float seaNoise=cloudNoise(seaUv)*sky.layers[4].z+cloudNoise(seaUv*sky.layers[4].x+sky.layers[4].y)*sky.layers[4].w;
        float seaHorizon=1.0-smoothstep(sky.layers[1].x,sky.layers[1].y,ray.y);
        float seaBreakup=smoothstep(sky.layers[1].z,sky.layers[1].w,seaNoise);
        vec3 seaColor=mix(sky.layers[3].rgb,sky.layers[2].rgb,daylight);
        color=mix(color,seaColor,seaBreakup*seaHorizon*sky.layers[0].w);
    }
    if(sky.layers[6].w>0.0&&clearNight>sky.layers[11].w&&sky.options.x>0.5&&sky.options.z>0.5){
        vec2 auroraUv=ray.xz/max(ray.y+sky.layers[11].x,sky.layers[11].y)*sky.layers[6].x+
            vec2(sky.weather.w*sky.layers[6].y,sky.weather.w*sky.layers[6].z);
        float curtain=cloudNoise(auroraUv*sky.layers[10].x)*sky.layers[10].w+
            cloudNoise(auroraUv*sky.layers[10].y+sky.layers[10].z)*(1.0-sky.layers[10].w);
        curtain=smoothstep(sky.layers[7].x,sky.layers[7].y,curtain)*smoothstep(sky.layers[7].z,sky.layers[7].w,ray.y)*clearNight;
        color+=mix(sky.layers[8].rgb,sky.layers[9].rgb,
            0.5+0.5*sin(sky.weather.w*sky.layers[11].z))*curtain*sky.layers[6].w;
    }
    if(sky.options.x>0.5&&sky.options.z>0.5&&ray.y>0.04){
        vec2 cirrusUv=ray.xz/max(ray.y+0.20,0.10);
        cirrusUv=cirrusUv*vec2(0.34,1.8)+
            vec2(sky.weather.w*0.0025,sky.weather.w*0.0007);
        float wisps=cloudNoise(cirrusUv)*0.58+
            cloudNoise(cirrusUv*2.13+19.0)*0.42;
        wisps=smoothstep(0.64,0.83,wisps)*smoothstep(0.04,0.28,ray.y)*
            (1.0-sky.weather.y);
        color+=vec3(0.42,0.48,0.56)*wisps*0.16;
    }
    if(sky.options.x>0.5&&ray.y>0.025&&(skyFlags&2u)==0u){
        vec2 uv=ray.xz/max(ray.y,0.06)*0.42+
            vec2(sky.weather.w*0.012,sky.weather.w*0.004);
        float noise=cloudNoise(uv)*0.65+cloudNoise(uv*2.07+13.0)*0.35;
        float coverage=mix(0.72,0.40,sky.weather.y);
        float cloud=smoothstep(coverage,coverage+0.15,noise)*smoothstep(0.025,0.16,ray.y);
        vec3 cloudColor=mix(vec3(0.82,0.86,0.90),vec3(0.12,0.14,0.17),
            sky.weather.y*0.72+sky.weather.z*0.28);
        color=mix(color,cloudColor,cloud*(0.36+sky.weather.y*0.54));
    }
    outColor=vec4(color,1.0);
}
