// Shared by the legacy and GI passes so AO and shafts use the same gates.
float screenAo(vec4 center,vec3 normal){
    float centerDistance=abs(center.z);
    uint policy=uint(post.sunScreen.z+0.5);
    int directions=int((policy>>1u)&15u);
    int steps=int((policy>>5u)&7u);
    float occlusion=0.0;
    float samples=0.0;
    if(center.z>0.01&&center.w<1.9){
        for(int direction=0;direction<8;++direction){
            if(direction>=directions)break;
            float angle=6.2831853*(float(direction)+0.37)/max(float(directions),1.0);
            vec2 axis=vec2(cos(angle),sin(angle));
            for(int stepIndex=1;stepIndex<=4;++stepIndex){
                if(stepIndex>steps)break;
                float radius=(2.0+float(stepIndex)*3.0)*
                    (1.0+min(centerDistance,96.0)*0.012);
                vec2 uv=vUv+axis*post.texelTime.xy*radius;
                vec4 neighbor=texture(surfaceData,clamp(uv,vec2(0.0),vec2(1.0)));
                if(neighbor.z<=0.01||neighbor.w>=1.9)continue;
                float neighborDistance=neighbor.z;
                float closer=smoothstep(0.18,1.8,
                    centerDistance-neighborDistance-float(stepIndex)*0.08);
                float facing=max(dot(normal,decodeNormal(neighbor.xy)),0.0);
                float range=1.0-smoothstep(1.3,3.5,abs(centerDistance-neighborDistance));
                occlusion+=closer*range*(0.95-0.52*facing);
                samples+=1.0;
            }
        }
    }
    float ao=1.0-clamp(occlusion/max(samples,1.0),0.0,1.0)*0.30;

    return ao;
}

float screenShafts(){
    uint policy=uint(post.sunScreen.z+0.5);
    int shaftSamples=int((policy>>8u)&31u);
    float shafts=0.0;
    if(shaftSamples>0&&(policy&1u)!=0u&&(policy&8192u)==0u){
        vec2 toSun=post.sunScreen.xy-vUv;
        float illumination=0.0;
        for(int i=1;i<=16;++i){
            if(i>shaftSamples)break;
            vec2 uv=vUv+toSun*(float(i)/float(shaftSamples))*0.92;
            float distanceValue=texture(surfaceData,
                clamp(uv,vec2(0.0),vec2(1.0))).z;
            illumination+=1.0-smoothstep(0.001,0.08,abs(distanceValue));
        }
        float clearWeather=1.0-clamp(post.environment.x*0.72+
            post.environment.y*0.55,0.0,0.92);
        float sunHeight=smoothstep(-0.02,0.28,post.celestial.y);
        float radial=1.0-smoothstep(0.08,1.15,length(toSun));
        shafts=illumination/max(float(shaftSamples),1.0)*clearWeather*
            sunHeight*radial*post.effects.w;
    }
    return shafts;
}
