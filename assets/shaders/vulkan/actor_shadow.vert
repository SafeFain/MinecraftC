#version 450
#extension GL_GOOGLE_include_directive : require
#include "model_pose.glsl"
layout(push_constant) uniform Shadow {mat4 matrix;} shadow;
layout(location=0) out vec2 uv;
layout(location=1) flat out vec3 mask;
void main(){
    ModelInstance data=instances[gl_InstanceIndex];
    uv=inUv;
    mask=vec3(data.params.xy,data.baseColor.a);
    gl_Position=shadow.matrix*modelPose(data)*vec4(inPosition,1);
}
