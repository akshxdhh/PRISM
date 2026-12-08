#version 460 core

in vec2 vGlyphUV;
in vec3 vCellColor;
in float vGlyphRawInk;

out vec4 FragColor;

uniform sampler2D uGlyphAtlasTex;
uniform vec4 uBackgroundColor;
uniform int uColourMode;  // 0=Full RGB, 1=256-Color, 2=Monochrome, 3=Grayscale
uniform int uUseLegacy;

vec3 quantize256Color(vec3 c) {
    // Standard xterm 6x6x6 cube quantization
    return round(clamp(c, 0.0, 1.0) * 5.0) / 5.0;
}

// Fill-aware hue-preserving colour normalization:
// Since glyph ink area already expresses brightness geometrically, typography glyphs (~10-32% ink)
// receive proportional foreground lift so dark shadows aren't double-darkened (L^2 crush),
// while keeping full RGB hue & saturation accurate across midtones and highlights.
vec3 preserveHueForeground(vec3 srgb, float rawInk) {
    float peak = max(srgb.r, max(srgb.g, srgb.b));
    if (peak <= 1e-4) {
        return vec3(0.0);
    }

    if (uUseLegacy != 0) {
        float lift = mix(1.28, 1.04, peak);
        return clamp(srgb * lift, 0.0, 1.0);
    }

    // Sparse/medium glyphs receive stronger foreground lift than solid block glyphs (where rawInk -> 1.0)
    float sparseFactor = 1.0 - smoothstep(0.18, 0.85, rawInk);
    float gammaPow = mix(0.92, 0.60, sparseFactor);
    float targetPeak = pow(peak, gammaPow);
    float floorLift = mix(1.02, 1.24, sparseFactor);
    targetPeak = clamp(max(targetPeak, peak) * mix(floorLift, 1.02, peak), 0.0, 1.0);

    return clamp(srgb * (targetPeak / peak), 0.0, 1.0);
}

void main() {
    float ink = texture(uGlyphAtlasTex, vGlyphUV).r;
    if (ink <= 0.005) {
        FragColor = vec4(uBackgroundColor.rgb, 1.0);
        return;
    }

    vec3 rgb = clamp(vCellColor, 0.0, 1.0);
    float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
    vec3 glyphColor = preserveHueForeground(rgb, vGlyphRawInk);

    if (uColourMode == 1) {
        glyphColor = quantize256Color(glyphColor);
    } else if (uColourMode == 2) {
        float monoLuma = dot(glyphColor, vec3(0.2126, 0.7152, 0.0722));
        glyphColor = vec3(0.76, 0.90, 1.00) * clamp(monoLuma, 0.0, 1.0);
    } else if (uColourMode == 3) {
        float gray = dot(glyphColor, vec3(0.2126, 0.7152, 0.0722));
        glyphColor = vec3(clamp(gray, 0.0, 1.0));
    }

    vec3 finalRgb = mix(uBackgroundColor.rgb, glyphColor, ink);
    FragColor = vec4(finalRgb, 1.0);
}
