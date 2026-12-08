#version 460 core

in vec2 vTexCoord;
out vec4 FragColor;

uniform sampler2D uAsciiTex;
uniform sampler2D uBloomTex;
uniform vec4 uBackgroundColor;
uniform vec2 uResolution;
uniform float uTime;

// 8 generative GPU effect intensities (0.0 = disabled)
uniform float uBloomIntensity;
uniform float uGlowIntensity;
uniform float uScanlineIntensity;
uniform float uChromaticIntensity;
uniform float uFilmGrainIntensity;
uniform float uGlitchIntensity;
uniform float uWaveIntensity;
uniform float uGradientIntensity;

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float hash11(float p) {
    p = fract(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return fract(p);
}

vec3 prismGradientPalette(float t) {
    vec3 a = vec3(0.50, 0.52, 0.56);
    vec3 b = vec3(0.45, 0.42, 0.44);
    vec3 c = vec3(1.00, 1.00, 1.00);
    vec3 d = vec3(0.58, 0.78, 0.96);
    return clamp(a + b * cos(6.28318 * (c * t + d)), 0.0, 1.0);
}

void main() {
    vec2 uv = vTexCoord;

    // 1. Wave distortion
    if (uWaveIntensity > 0.001) {
        float amp = 0.014 * uWaveIntensity;
        uv.x += sin(uv.y * 20.0 + uTime * 3.2) * amp;
        uv.y += cos(uv.x * 14.0 + uTime * 2.4) * (amp * 0.55);
    }

    // 2. Glitch (time-gated horizontal slice displacement)
    float glitchSplit = 0.0;
    if (uGlitchIntensity > 0.001) {
        float timeBucket = floor(uTime * 14.0);
        float burst = step(0.62 - 0.30 * uGlitchIntensity, hash11(timeBucket));
        float sliceY = floor(uv.y * 28.0);
        float sliceRand = hash11(sliceY + timeBucket * 19.7);
        float sliceTrigger = step(0.76 - 0.30 * uGlitchIntensity, sliceRand) * burst;
        float shift = (sliceRand - 0.5) * 0.08 * uGlitchIntensity * sliceTrigger;
        uv.x += shift;
        glitchSplit = 0.012 * uGlitchIntensity * sliceTrigger;
    }

    vec2 clampedUv = clamp(uv, 0.0, 1.0);

    // 3. Chromatic aberration (+ glitch RGB split)
    vec3 color;
    float totalShift = uChromaticIntensity * 0.0075;
    if (totalShift > 0.0001 || glitchSplit > 0.0001) {
        vec2 fromCenter = clampedUv - 0.5;
        vec2 offset = fromCenter * totalShift + vec2(glitchSplit, 0.0);
        color.r = texture(uAsciiTex, clamp(clampedUv + offset, 0.0, 1.0)).r;
        color.g = texture(uAsciiTex, clampedUv).g;
        color.b = texture(uAsciiTex, clamp(clampedUv - offset, 0.0, 1.0)).b;
    } else {
        color = texture(uAsciiTex, clampedUv).rgb;
    }

    // 4. Bloom & Glow
    if (uBloomIntensity > 0.001 || uGlowIntensity > 0.001) {
        vec3 bloomSample = texture(uBloomTex, clampedUv).rgb;
        float radianceWeight = uBloomIntensity * 1.10 + uGlowIntensity * 0.85;
        // Screen-like soft additive blend prevents harsh clipping
        color = color + bloomSample * radianceWeight * (1.0 - color * 0.45);
    }

    // 5. Colour gradients (applied proportionally to visible glyph brightness so background stays clean)
    if (uGradientIntensity > 0.001) {
        float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
        float bgLuma = dot(uBackgroundColor.rgb, vec3(0.2126, 0.7152, 0.0722));
        float inkMask = smoothstep(bgLuma + 0.015, bgLuma + 0.16, luma);
        float gradT = uv.x * 0.65 + uv.y * 0.35 + uTime * 0.08;
        vec3 gradColor = prismGradientPalette(gradT);
        color = mix(color, gradColor * max(luma * 1.25, 0.25), uGradientIntensity * 0.75 * inkMask);
    }

    // 6. Scanlines
    if (uScanlineIntensity > 0.001) {
        float scan = 0.5 + 0.5 * sin(gl_FragCoord.y * 1.5707963);
        float darken = 1.0 - uScanlineIntensity * 0.42 * (1.0 - scan);
        color *= darken;
    }

    // 7. Film grain
    if (uFilmGrainIntensity > 0.001) {
        float noise = hash12(gl_FragCoord.xy + vec2(fract(uTime * 19.37) * 512.0, fract(uTime * 7.13) * 512.0));
        color += (noise - 0.5) * (0.14 * uFilmGrainIntensity);
    }

    FragColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
