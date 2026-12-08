#version 460 core

in vec2 vTexCoord;
out vec4 FragColor;

uniform sampler2D uInputTex;
uniform int uMode;          // 0 = bright/glow extract, 1 = separable Gaussian blur
uniform vec2 uTexelSize;
uniform vec2 uDirection;
uniform float uThreshold;   // Lower threshold when Glow is active

void main() {
    if (uMode == 0) {
        vec3 c = texture(uInputTex, vTexCoord).rgb;
        float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
        float soft = smoothstep(uThreshold, uThreshold + 0.25, luma);
        FragColor = vec4(c * soft, 1.0);
        return;
    }

    // 9-tap separable Gaussian blur
    const float weights[5] = float[5](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216);
    vec2 stepUv = uDirection * uTexelSize;

    vec3 result = texture(uInputTex, vTexCoord).rgb * weights[0];
    for (int i = 1; i < 5; ++i) {
        vec2 offset = stepUv * float(i);
        result += texture(uInputTex, clamp(vTexCoord + offset, 0.0, 1.0)).rgb * weights[i];
        result += texture(uInputTex, clamp(vTexCoord - offset, 0.0, 1.0)).rgb * weights[i];
    }
    FragColor = vec4(result, 1.0);
}
