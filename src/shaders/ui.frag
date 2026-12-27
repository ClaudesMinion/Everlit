#version 450
// The menu's colours (sRGB) in the swapchain's encoding. SPACE 0: UNORM; 1: an sRGB view (the attachment encodes);
// 2: HDR10 (PQ, BT.2020); 3: scRGB. NITS: what the menu's white is in HDR. A corner left of the texture is a grey, for the
// calibration's pictures (Menu::calibrate): the 10-bit code -1 - u in HDR10 (the GPU's pow is not exact enough in PQ), nits in scRGB.
layout(location = 0) out vec4 fColor;
layout(set = 0, binding = 0) uniform texture2D _Texture;
layout(set = 1, binding = 0) uniform sampler _Sampler;
layout(location = 0) in struct { vec4 Color; vec2 UV; } In;
const float NITS = 203.0;
vec3 lin(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
vec3 pq(vec3 nits) {
    const vec3 p = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(2610.0 / 16384.0));
    return pow((3424.0 / 4096.0 + 2413.0 / 128.0 * p) / (1.0 + 2392.0 / 128.0 * p), vec3(2523.0 / 32.0));
}
void main() {
#if SPACE == 2
    if (In.UV.x <= -1.0) { fColor = vec4(vec3(round(-1.0 - In.UV.x) / 1023.0), 1.0); return; }
#elif SPACE == 3
    if (In.UV.x <= -1.0) { fColor = vec4(vec3(-1.0 - In.UV.x) / 80.0, 1.0); return; }
#endif
    vec4 c = In.Color * texture(sampler2D(_Texture, _Sampler), In.UV);
#if SPACE == 1
    c.rgb = lin(c.rgb);
#elif SPACE == 2
    const vec3 l = lin(c.rgb);
    c.rgb = pq(NITS * vec3(dot(vec3(0.6274039, 0.3292830, 0.0433131), l), dot(vec3(0.0690973, 0.9195404, 0.0113623), l),
                           dot(vec3(0.0163914, 0.0880133, 0.8955953), l)));
#elif SPACE == 3
    c.rgb = lin(c.rgb) * (NITS / 80.0);
#endif
#if SPACE == 1 || SPACE == 3
    // blended in linear light, a dark panel lets far more through than its alpha says: cover as it does in SDR
    c.a = mix(1.0 - pow(1.0 - c.a, 2.2), c.a, clamp(dot(In.Color.rgb, vec3(1.0 / 3.0)) * 2.0, 0.0, 1.0));
#endif
    fColor = c;
}
