#version 450

layout(location=0) in vec4 inPositionAndWidth;
layout(location=1) in vec2 inDepthAndHeight;
layout(location=2) in uint inVisibleFaces;
layout(location=3) in vec4 inCornerDensity;
layout(push_constant) uniform CloudUniforms {
    mat4 viewProjection;
    vec4 origin;
    vec4 color;
    vec4 lighting;
    vec4 nearRegion;
} cloud;
layout(location=0) flat out vec3 faceNormal;
layout(location=2) out vec2 relativePosition;

layout(location=3) out vec3 viewRay;
layout(location=4) out vec2 cellUv;
layout(location=5) flat out vec4 density;
layout(location=6) flat out vec3 cellShape;
const vec3 positions[36]=vec3[36](
    vec3(0,0,0),vec3(1,0,0),vec3(1,1,0),vec3(0,0,0),vec3(1,1,0),vec3(0,1,0),
    vec3(1,0,1),vec3(0,0,1),vec3(0,1,1),vec3(1,0,1),vec3(0,1,1),vec3(1,1,1),
    vec3(0,0,1),vec3(0,0,0),vec3(0,1,0),vec3(0,0,1),vec3(0,1,0),vec3(0,1,1),
    vec3(1,0,0),vec3(1,0,1),vec3(1,1,1),vec3(1,0,0),vec3(1,1,1),vec3(1,1,0),
    vec3(0,1,0),vec3(1,1,0),vec3(1,1,1),vec3(0,1,0),vec3(1,1,1),vec3(0,1,1),
    vec3(0,0,1),vec3(1,0,1),vec3(1,0,0),vec3(0,0,1),vec3(1,0,0),vec3(0,0,0));
const vec3 normals[6]=vec3[6](
    vec3(0,0,-1),vec3(0,0,1),vec3(-1,0,0),
    vec3(1,0,0),vec3(0,1,0),vec3(0,-1,0));

void main(){
    int face=gl_VertexIndex/6;
    // All six vertices share the instance mask. Clip the entire hidden
    // face before rasterization in both the far and near projections.
    if((inVisibleFaces&(1u<<uint(face)))==0u){
        gl_Position=vec4(2.0,0.0,0.0,1.0);
        return;
    }
    vec3 size=vec3(inPositionAndWidth.w,inDepthAndHeight.y,inDepthAndHeight.x);
    vec3 world=cloud.origin.xyz+inPositionAndWidth.xyz+positions[gl_VertexIndex]*size;
    faceNormal=normals[face];
    relativePosition=world.xz;
    viewRay=world-vec3(0.0,cloud.color.a,0.0);
    cellUv=positions[gl_VertexIndex].xz;
    cellShape=vec3(16.0/size.xz, inPositionAndWidth.y);
    density=inCornerDensity;
    gl_Position=cloud.viewProjection*vec4(world,1.0);
}
