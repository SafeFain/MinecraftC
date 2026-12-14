#version 450

#extension GL_GOOGLE_include_directive : require
#include "model_pose.glsl"
layout(location=3) flat out uint instanceIndex;
layout(location=0) out vec2 uv;
layout(location=1) out vec3 normal;
layout(location=2) out vec3 worldPosition;

void main() {
    instanceIndex=gl_InstanceIndex;
    ModelInstance data=instances[instanceIndex];
    ModelEnvironment environment=environments[data.indices.z];
    mat4 transform=modelPose(data);
    vec4 world=transform*vec4(inPosition,1.0);
    uv=inUv;
    if(data.accent.w>0.5) uv.x=(uv.x+data.accent.w-1.0)/3.0;
    // Collapsed accessory joints produce no triangles and have no normal matrix.
    if(all(equal(transform[0].xyz,vec3(0)))) {
        gl_Position=vec4(0,0,-1,1);
        worldPosition=vec3(0);
        normal=inNormal;
        return;
    }
    normal=normalize(transpose(inverse(mat3(transform)))*inNormal);
    worldPosition=world.xyz;
    gl_Position=environment.viewProjection*world;
}
