layout(set=LIGHT_SET,binding=0) uniform ChunkEnvironment {
    vec4 cameraPosition; // w: clear daylight weight
    vec4 lightDirection; // xyz: direct-light direction; w: dimension ambient visibility floor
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
    vec4 cascadeTexel;
    vec4 cascadeDepth;
    mat4 actorMatrix;
    vec4 actorRange;
    vec4 cloudGrid;
    uvec4 coverage[32];
    mat4 inverseVP;
    mat4 vp;
    vec4 horizon;
    vec4 zenith;
    uvec4 terrainTiles; // sand, dirt, stone, grass top
    uvec4 thickClouds[32];
} environment;
layout(set=LIGHT_SET,binding=1) uniform sampler2D shadowMap;
layout(set=LIGHT_SET,binding=2) uniform sampler2D actorShadow;

float cloudCell(ivec2 cell){
    cell=clamp(cell,ivec2(0),ivec2(63));
    int word=cell.y*2+cell.x/32;
    uint mask=1u<<uint(cell.x%32);
    return (environment.coverage[word/4][word%4]&mask)==0u?0.0:
        ((environment.thickClouds[word/4][word%4]&mask)!=0u?1.0:0.64);
}

float cloudVisibility(vec3 p){
    vec3 l=environment.lightDirection.xyz;
    if(environment.cloudGrid.w<=0.0||l.y<=0.045||p.y>=192.0)return 1.0;
    vec2 cell=(p.xz+l.xz*((192.0-p.y)/l.y)-environment.cloudGrid.xy)/16.0;
    float weight=1.0-smoothstep(28.0,31.0,max(abs(cell.x),abs(cell.y)));
    if(weight<=0.0)return 1.0;
    cell+=31.5;
    ivec2 c=ivec2(floor(cell));
    vec2 f=smoothstep(vec2(0.14),vec2(0.86),fract(cell));
    float covered=mix(mix(cloudCell(c),cloudCell(c+ivec2(1,0)),f.x),
        mix(cloudCell(c+ivec2(0,1)),cloudCell(c+ivec2(1)),f.x),f.y);
    return 1.0-covered*weight*environment.cloudGrid.w;
}

float terrainVisibility(vec3 p,vec3 n,int cascade,int count){
    vec4 clip=environment.shadowMatrices[cascade]*vec4(p,1);
    vec3 at=clip.xyz/clip.w;
    at.xy=at.xy*0.5+0.5;
    if(any(lessThanEqual(at,vec3(0)))||any(greaterThanEqual(at,vec3(1))))return 1.0;
    int cols=int(environment.shadowOptions.z);
    vec2 grid=vec2(cols,(count+cols-1)/cols);
    vec2 cell=vec2(cascade%cols,cascade/cols);
    vec2 texel=1.0/(grid*environment.shadowOptions.y);
    vec2 uv=(cell+at.xy)/grid;
    vec2 lo=cell/grid+texel*0.5,hi=(cell+1.0)/grid-texel*0.5;
    float slope=1.0-clamp(dot(n,environment.lightDirection.xyz),0.0,1.0);
    float bias=(0.30+1.3*slope)*environment.cascadeTexel[cascade]*
               environment.cascadeDepth[cascade];
    float z=at.z-bias;
    int samples=int(environment.visualParams.w);
    if(samples==0)samples=cascade==0&&count>1?4:1;
    if(cascade>0)samples=min(samples,4);
    if(samples==1)return step(z,textureLod(shadowMap,clamp(uv,lo,hi),0).r);
    const vec2 disk[12]=vec2[12](vec2(-.45,-.45),vec2(.45,.45),vec2(-.45,.45),
        vec2(.45,-.45),vec2(-.94,.14),vec2(.94,-.14),vec2(.14,.94),vec2(-.14,-.94),
        vec2(-.68,-.74),vec2(.68,.74),vec2(-.74,.68),vec2(.74,-.68));
    float radius=1.05;
    if(samples>4){
        float gap=0.0;
        int blockers=int(environment.visualParams.z);
        for(int i=0;i<blockers;++i)
            gap=max(gap,z-textureLod(shadowMap,clamp(uv+disk[i]*texel*2.0,lo,hi),0).r);
        radius+=min(gap*180.0,1.4);
    }
    float sum=0.0;
    for(int i=0;i<samples;++i)
        sum+=step(z,textureLod(shadowMap,clamp(uv+disk[i]*texel*radius,lo,hi),0).r);
    return sum/float(samples);
}

float shadowVisibility(vec3 p,vec3 n){
    float clouds=cloudVisibility(p);
    int count=int(environment.shadowOptions.x);
    if(count==0)return clouds;
    float d=length(p-environment.cameraPosition.xyz);
    int c=0;
    if(count>1&&d>environment.shadowSplits.x)c=1;
    if(count>2&&d>environment.shadowSplits.y)c=2;
    float split=environment.shadowSplits[c];
    float visible=1.0;
    if(d<split){
        visible=terrainVisibility(p,n,c,count);
        if(d>0.88*split)visible=mix(visible,c+1<count?terrainVisibility(p,n,c+1,count):1.0,
                                  smoothstep(0.88*split,split,d));
    }
    vec4 range=environment.actorRange;
    if(d<range.x&&visible>0.0){
        vec3 at=(environment.actorMatrix*vec4(p,1)).xyz;
        at.xy=at.xy*0.5+0.5;
        if(all(greaterThan(at,vec3(0)))&&all(lessThan(at,vec3(1)))){
            float actor=0.0;
            for(int i=0;i<4;++i){
                vec2 offset=(vec2(i&1,i>>1)-0.5)*range.y;
                actor+=step(at.z-range.z,textureLod(actorShadow,at.xy+offset,0).r)*0.25;
            }
            visible=min(visible,mix(actor,1.0,smoothstep(0.80*range.x,range.x,d)));
        }
    }
    return clouds*mix(0.045,1.0,visible);
}
