#version 450
// Auto HDR: the game's SDR picture as HDR10 (PQ, BT.2020). Up to the knee white stays paper white; above it brightness rises to the peak.
layout(location = 0) out vec4 hdr;
layout(set = 0, binding = 0) uniform sampler2D sdr;
layout(push_constant) uniform P { float paper, peak, knee; uint decode; } p;   // nits, nits, 0..1; decode: the view is UNORM, so sRGB is undone here
vec3 linear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
vec3 pq(vec3 nits) {
    const vec3 v = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(2610.0 / 16384.0));
    return pow((3424.0 / 4096.0 + 2413.0 / 128.0 * v) / (1.0 + 2392.0 / 128.0 * v), vec3(2523.0 / 32.0));
}
vec3 to2020(vec3 v) {
    return vec3(dot(vec3(0.6274039, 0.3292830, 0.0433131), v), dot(vec3(0.0690973, 0.9195404, 0.0113623), v), dot(vec3(0.0163914, 0.0880133, 0.8955953), v));
}
void main() {
    vec3 c = clamp(texelFetch(sdr, ivec2(gl_FragCoord.xy), 0).rgb, 0.0, 1.0);
    if (p.decode != 0u) c = linear(c);
    const float m = max(c.r, max(c.g, c.b)), t = clamp((m - p.knee) / (1.0 - p.knee), 0.0, 1.0);
    const float gain = 1.0 + max(p.peak / p.paper - 1.0, 0.0) * t * t * t;
    hdr = vec4(pq(max(to2020(c * gain * p.paper), vec3(0.0))), 1.0);
}
