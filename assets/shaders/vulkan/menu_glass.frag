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
    vec2 light = (g.sampling.xy-.5)*g.rect.zw;
    vec2 delta = (p-light)/scale;
    vec3 tint = pow(g.tint.rgb,vec3(2.2));
    if (panel < .5) {
        // Controls blend over the continuous lens. Never reintroduce sharp
        // backdrop detail beneath a label, even while tracking the pointer.
        float spot = exp(-dot(delta,delta)/(82.*82.));
        float sheen = .014*(1.-p.y/halfSize.y);
        vec3 fill = tint + vec3(sheen+.025*hover+.075*spot*hover*(1.-focus));
        fill *= 1.-.42*press;
        float ring = focus*(1.-smoothstep(1.6,2.2,depth));
        vec3 ink = mix(fill,vec3(.83,.91,.96),ring);
        outColor = vec4(encode(ink),alpha*g.shape.w*mix(g.tint.a,1.,ring));
        return;
    }

    // Bend the view ray through a rolled lip (air to glass, IOR 1.48).
    // The shallow curvature across the face also bows lines that intersect
    // a straight edge at right angles. Keep distances in logical pixels.
    float bevel = clamp(radius/scale,1.,22.);
    float roll = max(0.,1.-depth/bevel);
    vec2 pos = p/halfSize;
    vec2 tangent = pos-n*dot(pos,n);
    vec2 slope = .96*n*roll*roll + (.035+.21*roll)*pos + .72*roll*tangent;
    float sinI = min(length(slope),.965);
    float cosI = sqrt(1.-sinI*sinI);
    float sinT = sinI/1.48;
    float cosT = sqrt(1.-sinT*sinT);
    float shift = (sinI*cosT-cosI*sinT)/(cosI*cosT+sinI*sinT);
    vec2 ray = slope/max(.001,length(slope));
    vec2 texel = 1./vec2(textureSize(backdrop,0));
    vec2 refracted = uv-ray*texel*scale*bevel*1.22*shift;
    // Sample the soft and sharp images along the same ray. A wider
    // footprint on the face keeps scenery from competing with the text.
    vec2 spread = texel*scale*3.5;
    vec3 soft = .25*(linearize(texture(blurred,refracted+spread).rgb)
                   + linearize(texture(blurred,refracted-spread).rgb)
                   + linearize(texture(blurred,refracted+vec2(spread.x,-spread.y)).rgb)
                   + linearize(texture(blurred,refracted+vec2(-spread.x,spread.y)).rgb));
    float edge = smoothstep(.10,.69,roll);
    vec3 bg = mix(soft,sampleSharp(refracted),edge*.92);
    float lum = dot(bg,vec3(.2126,.7152,.0722));
    vec3 transmission = mix(vec3(lum),bg,.76+.18*edge);
    float gain = inversesqrt(1.+lum*lum*mix(87.,8.,edge));
    vec3 body = mix(transmission*gain,tint,g.tint.a*(1.-.72*edge));

    // Directional glints are confined to the grazing angles. The ambient
    // reflection follows the pointer without adding a uniform luminous rim.
    vec2 face = normalize(n+.46*pos+vec2(.0001));
    vec2 dir = normalize(vec2(-.64,-.77)+.36*light/halfSize);
    float incidence = dot(face,dir);
    float spec = pow(max(incidence,0.),12.)+.52*pow(max(-incidence,0.),16.);
    float rim = 1.-smoothstep(.0,1.1,depth);
    float fresnel = .038+.962*pow(1.-cosI,5.);
    float spot = exp(-dot(delta,delta)/(125.*125.));
    body *= 1.-.16*edge*(1.-rim);
    body += vec3(.91,.96,1.)*(fresnel*(.06+edge*(.42*spec+.20*spot))
                          + rim*(.032+.29*spec+.075*spot));
    outColor = vec4(encode(body),alpha*g.shape.w);
}
