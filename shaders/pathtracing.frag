#version 430 core
in vec2 uv;
layout(binding = 0) uniform sampler2D hdr;
layout(location = 0) uniform float exposure;
out vec4 fragColor;
void main() {
    vec3 x = max(texture(hdr, uv).rgb * exp2(exposure), vec3(0));
    // Filmic shoulder, then linear RGB to sRGB for an ordinary 8-bit buffer.
    vec3 c = clamp((x * (2.51*x + 0.03)) / (x * (2.43*x + 0.59) + 0.14), 0.0, 1.0);
    vec3 srgb = mix(12.92*c, 1.055*pow(c, vec3(1.0/2.4)) - 0.055, greaterThan(c, vec3(0.0031308)));
    fragColor = vec4(srgb, 1);
}
