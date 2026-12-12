#version 450
layout(set=0,binding=0) uniform sampler2D baseTexture;
layout(location=0) in vec2 uv;
layout(location=1) flat in vec3 mask;
void main(){
    if(mask.x>0.0&&mask.z*(mask.y>0.5?texture(baseTexture,uv).a:1.0)<mask.x)discard;
}
