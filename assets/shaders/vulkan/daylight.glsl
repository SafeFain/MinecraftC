// Linear scene light. Block emission is independent of daylight and sky occlusion.
vec3 surfaceLight(vec3 n, vec3 sun, vec3 direct, vec3 ambient, vec2 light,
                  float visibility, float ao, float skyFloor, float transmission) {
    float sky=pow(clamp(light.x,0.0,1.0),1.20);
    float local=pow(clamp(light.y,0.0,1.0),1.35);
    float nl=dot(n,sun);
    float hemisphere=clamp(0.5+0.5*n.y,0.0,1.0);
    vec3 bounce=mix(vec3(0.40,0.36,0.32),vec3(0.57,0.61,0.65),hemisphere);
    vec3 fill=ambient*mix(bounce,vec3(0.72),step(0.001,skyFloor))*max(sky,skyFloor);
    float diffuse=max(nl,0.0)+transmission*max(-nl,0.0);
    vec3 beam=direct*sky*visibility*diffuse;
    vec3 torch=vec3(1.0,0.72,0.38)*local*1.15;
    return max(max(fill,torch)*ao+beam*mix(1.0,ao,0.42),vec3(0.025));
}

vec3 airPerspective(vec3 color, vec3 horizon, float distanceToEye,
                    float nearRange, float farRange, float rain, float outdoor, float clearSun) {
    float start=min(nearRange*0.27,36.0);
    float d=max(distanceToEye-start,0.0);
    float span=max(farRange-start,1.0);
    float haze=d/max(nearRange,1.0);
    float extinction=3.6*(d/span)*(d/span)+haze*(0.21+rain*0.63)*outdoor;
    // Keep the streaming boundary concealed even on clear days.
    extinction*=1.0-0.34*clearSun*(1.0-smoothstep(0.58,0.98,d/span));
    return mix(color,horizon,1.0-exp(-extinction));
}
