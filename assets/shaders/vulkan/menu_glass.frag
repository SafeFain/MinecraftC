#version 450
// Original menu material inspired by iyinchao/liquid-glass-studio.
// All surfaces sample the same text-free, post-processed backdrop.
layout(location=0) in vec2 uv;
layout(location=0) out vec4 outColor;
layout(set=0,binding=0) uniform sampler2D backdrop;
layout(set=0,binding=1) uniform sampler2D blurred;
layout(push_constant) uniform Glass {
    vec4 rect;
    vec4 tint;
    vec4 shape;
    vec4 interaction;
    vec4 sampling;
} g;

vec3 linearize(vec3 c) {
    return g.interaction.w > .5 ? pow(c,vec3(2.2)) : c;
}
vec3 encode(vec3 c) {
    return g.interaction.w > .5 ? pow(max(c,vec3(0)),vec3(1./2.2)) : c;
}
vec3 sampleSharp(vec2 p) {
    return linearize(texture(backdrop,p).rgb);
}

// Paired bilinear samples approximate a nine-tap separable Gaussian.
vec3 gaussian(vec2 stepUV) {
    vec2 a = stepUV*1.384615, b = stepUV*3.230769;
    return sampleSharp(uv)*.227027 +
           (sampleSharp(uv-a)+sampleSharp(uv+a))*.316216 +
           (sampleSharp(uv-b)+sampleSharp(uv+b))*.070270;
}

// Rounded rectangle with continuous superelliptic corners.
float surfaceDistance(vec2 p, vec2 halfSize, float radius) {
    vec2 q = abs(p)-halfSize+radius;
    vec2 v = max(q,0.);
    float roundCorner = length(v);
    float squareCorner = sqrt(sqrt(dot(v*v,v*v)));
    return mix(roundCorner,squareCorner,.30) + min(max(q.x,q.y),0.)-radius;
}

void main() {
    if (g.sampling.z < .5) {
        outColor = vec4(texture(backdrop,uv).rgb,1.);
        return;
    }
    if (g.sampling.z < 1.5) {
        outColor = vec4(encode(gaussian(g.sampling.xy)),1.);
        return;
    }
    float scale = g.shape.y;
    float panel = g.shape.z;
    float hover = g.interaction.x, focus = g.interaction.y, press = g.interaction.z;
    vec2 halfSize = .5*g.rect.zw;
    vec2 p = gl_FragCoord.xy-g.rect.xy-halfSize;
    float radius = min(g.shape.x*scale,min(halfSize.x,halfSize.y));
    float d = surfaceDistance(p,halfSize,radius);
    vec2 grad = vec2(dFdx(d),dFdy(d));
    vec2 n = grad/max(length(grad),.001);
    float alpha = 1.-smoothstep(-.75,.75,d);
    float depth = max(-d,0.)/scale;
    float bevel = min(radius/scale,mix(7.,14.,panel));
    float edge = 1.-smoothstep(0.,bevel,depth);
    float rim = 1.-smoothstep(.15,1.4+.6*focus,depth);
    float fresnel = edge*edge*edge;
    vec2 texel = 1./vec2(textureSize(backdrop,0));
    vec2 bend = n*texel*scale*bevel*(.76+.22*hover-.18*press)*edge;
    vec2 refracted = uv-bend;
    vec3 sharp = sampleSharp(refracted);
    sharp.r = sampleSharp(refracted-.045*bend).r;
    sharp.b = sampleSharp(refracted+.045*bend).b;
    vec3 soft = linearize(texture(blurred,uv-.45*bend).rgb);
    vec3 bg = mix(soft,sharp,.10+.80*edge);

    // Compress bright skies and snow beneath labels, keeping dark scenes legible.
    float lum = dot(bg,vec3(.2126,.7152,.0722));
    vec3 tint = pow(g.tint.rgb,vec3(2.2));
    vec3 body = mix(bg/(1.+lum*5.5),tint,g.tint.a);
    body += vec3(.014,.021,.025)*(1.-smoothstep(-1.,1.,p.y/halfSize.y))*(1.-panel);
    body *= 1.+.14*hover-.18*press;
    vec2 light = (g.sampling.xy-.5)*g.rect.zw;
    // A gently curved face sweeps the highlight along straight edges too.
    vec2 face = normalize(n+.52*p/halfSize+vec2(.0001));
    vec2 direction = normalize(vec2(-.66,-.75)+.48*hover*(light/halfSize));
    float spec = pow(max(dot(face,direction),0.),6.)+.72*pow(max(dot(face,-direction),0.),8.);
    float spot = exp(-dot(p-light,p-light)/max(1.,9.*halfSize.y*halfSize.y));
    vec3 ice = vec3(.76,.96,1.);
    vec3 accent = g.tint.r>g.tint.g ? vec3(1.,.32,.26) : vec3(.22,1.,.72);
    body += ice*hover*spot*(.047+.12*edge);
    body += mix(bg,ice,.06)*edge*.40;
    body *= 1.-.32*edge*(1.-rim);
    body += ice*(.012+.16*spec)*fresnel;
    body += mix(ice,accent,max(focus,.55*hover))*rim*(.052+.68*spec+.35*focus+.15*hover);
    outColor = vec4(encode(body),alpha*g.shape.w);
}
