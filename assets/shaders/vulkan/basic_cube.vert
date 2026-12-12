#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec2 inUv;

layout(push_constant) uniform FrameUniforms {
    mat4 modelViewProjection;
    vec4 atlasAndLighting;
    vec4 chunkOrigin;
    vec4 tint;
    vec4 worldLight;
} frame;

layout(location = 0) out vec2 textureUv;

layout(location=1) out vec4 clipPosition;
void main() {
    gl_Position = frame.modelViewProjection * vec4(inPosition, 1.0);
    textureUv = inUv;
    clipPosition=gl_Position;
}
