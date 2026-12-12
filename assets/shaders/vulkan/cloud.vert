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
layout(location=1) flat out uint faceVisible;
layout(location=2) out vec2 relativePosition;

layout(location=3) out vec3 viewRay;
layout(location=4) out vec4 edgeDistance;
layout(location=5) out float thickness;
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
    vec3 size=vec3(inPositionAndWidth.w,inDepthAndHeight.y,inDepthAndHeight.x);
    vec3 world=cloud.origin.xyz+inPositionAndWidth.xyz+positions[gl_VertexIndex]*size;
    faceNormal=normals[face];
    faceVisible=(inVisibleFaces>>uint(face))&1u;
    relativePosition=world.xz;
    viewRay=world-vec3(0.0,cloud.color.a,0.0);
    vec2 local=positions[gl_VertexIndex].xz*size.xz;
    edgeDistance=vec4(local,size.xz-local);
    // Only brighten exposed edges, never seams inside a large cloud bank.
    // CloudFace bits are -Z,+Z,-X,+X. Distances are -X,-Z,+X,+Z.
    if((inVisibleFaces&4u)==0u)edgeDistance.x=64.0;
    if((inVisibleFaces&1u)==0u)edgeDistance.y=64.0;
    if((inVisibleFaces&8u)==0u)edgeDistance.z=64.0;
    if((inVisibleFaces&2u)==0u)edgeDistance.w=64.0;
    vec2 corner=positions[gl_VertexIndex].xz;
    thickness=mix(mix(inCornerDensity.x,inCornerDensity.y,corner.x),
                  mix(inCornerDensity.z,inCornerDensity.w,corner.x),corner.y);
    gl_Position=cloud.viewProjection*vec4(world,1.0);
}
