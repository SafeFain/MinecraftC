#version 450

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
layout(location=4) in vec4 edgeDistance;
layout(location=5) in float thickness;
layout(location=0) out vec4 outColor;
void main(){
    if(faceVisible==0u)discard;
    // Match the chunk streamer's circular region after the far depth clear.
    // Outside it, retain the far terrain's occlusion of the background clouds.
    if(cloud.nearRegion.w>0.0){
        vec2 chunk=floor((relativePosition-cloud.nearRegion.xy)/cloud.nearRegion.w);
        if(dot(chunk,chunk)>cloud.nearRegion.z)discard;
    }
    vec3 sun=normalize(cloud.lighting.xyz);
    vec3 eye=normalize(viewRay);
    float direct=max(dot(faceNormal,sun),0.0);
    float clear=1.0-cloud.lighting.w;
    float rim=1.0-smoothstep(0.0,3.8,min(min(edgeDistance.x,edgeDistance.y),
        min(edgeDistance.z,edgeDistance.w)));
    float through=pow(max(dot(eye,sun),0.0),6.0);
    float detail=cloud.origin.w;
    float low=1.0-smoothstep(0.04,0.5,sun.y);
    vec3 beam=mix(vec3(1.0,0.985,0.955),vec3(1.0,0.67,0.39),low);
    vec3 fill=mix(vec3(0.58,0.70,0.86),vec3(0.82,0.88,0.96),faceNormal.y*0.5+0.5);
    float core=smoothstep(0.12,0.94,thickness);
    float edge=rim*abs(faceNormal.y)*(1.0-core);
    float scatter=(0.033*edge+0.085*(1.0-core)+through*(0.10+0.16*edge))*detail;
    fill*=1.0-0.14*core*detail*max(-faceNormal.y,0.0);
    vec3 color=cloud.color.rgb*(fill+beam*(direct*0.28+scatter)*clear);
    outColor=vec4(color,1.0);
}
