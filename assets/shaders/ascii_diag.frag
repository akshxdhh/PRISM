#version 460 core

in vec2 vTexCoord;
out vec4 FragColor;

uniform sampler2D uCellGridTex;
uniform sampler2D uCellDiagTex;
uniform sampler2D uGlyphLutTex;

uniform int uGridCols;
uniform int uGridRows;
uniform vec2 uViewportSize;
uniform vec2 uContentSize;
uniform int uFitToWindow;
uniform float uCharScale;
uniform vec4 uBackgroundColor;
uniform int uDiagMode; // 3=LuminanceMap, 4=EdgeMap, 5=GlyphCoverageMap, 6=LumaComparison

vec3 coverageHeatmap(float t) {
    t = clamp(t, 0.0, 1.0);
    vec3 c0 = vec3(0.04, 0.07, 0.16);
    vec3 c1 = vec3(0.09, 0.42, 0.68);
    vec3 c2 = vec3(0.18, 0.80, 0.54);
    vec3 c3 = vec3(0.96, 0.84, 0.24);
    vec3 c4 = vec3(0.98, 0.36, 0.22);
    if (t < 0.25) return mix(c0, c1, t / 0.25);
    if (t < 0.50) return mix(c1, c2, (t - 0.25) / 0.25);
    if (t < 0.75) return mix(c2, c3, (t - 0.50) / 0.25);
    return mix(c3, c4, (t - 0.75) / 0.25);
}

void main() {
    vec2 contentNormSize = vec2(1.0);
    if (uContentSize.x > 0.0 && uContentSize.y > 0.0 && uViewportSize.x > 0.0 && uViewportSize.y > 0.0) {
        if (uFitToWindow != 0) {
            float vpAspect = uViewportSize.x / uViewportSize.y;
            float cntAspect = uContentSize.x / uContentSize.y;
            if (vpAspect > cntAspect) {
                contentNormSize.x = cntAspect / vpAspect;
            } else {
                contentNormSize.y = vpAspect / cntAspect;
            }
        } else {
            contentNormSize = (uContentSize * uCharScale) / uViewportSize;
        }
    }

    vec2 contentOrigin = 0.5 - 0.5 * contentNormSize;
    vec2 localUv = (vTexCoord - contentOrigin) / max(contentNormSize, vec2(1e-5));
    if (localUv.x < 0.0 || localUv.x > 1.0 || localUv.y < 0.0 || localUv.y > 1.0) {
        FragColor = uBackgroundColor;
        return;
    }

    ivec2 cellCoord = ivec2(
        clamp(int(localUv.x * float(uGridCols)), 0, max(uGridCols - 1, 0)),
        clamp(int(localUv.y * float(uGridRows)), 0, max(uGridRows - 1, 0))
    );

    vec4 cell = texelFetch(uCellGridTex, cellCoord, 0);
    vec4 diag = texelFetch(uCellDiagTex, cellCoord, 0);
    int glyphIdx = int(cell.a + 0.5);
    vec4 m1 = texelFetch(uGlyphLutTex, ivec2(glyphIdx, 1), 0);

    float srcLuma = clamp(diag.r, 0.0, 1.0);
    float edgeMag = clamp(diag.g, 0.0, 1.0);
    float vEdge = clamp(diag.b, 0.0, 1.0);
    float hEdge = clamp(diag.a, 0.0, 1.0);
    float glyphCov = clamp(m1.z, 0.0, 1.0);
    float normLum = clamp(m1.x, 0.0, 1.0);

    if (uDiagMode == 3) {
        // Luminance Map: graded perceptual target luminance
        float renLuma = clamp(dot(cell.rgb, vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
        vec3 col = mix(vec3(srcLuma), vec3(normLum), 0.35);
        col = mix(col, vec3(renLuma), 0.25);
        FragColor = vec4(col, 1.0);
        return;
    }

    if (uDiagMode == 4) {
        // Edge & Orientation Map: R = vertical stroke |dx|, G = horizontal stroke |dy|, B = isotropic magnitude
        vec3 col = vec3(vEdge, hEdge, edgeMag * 0.65);
        FragColor = vec4(clamp(col, 0.0, 1.0), 1.0);
        return;
    }

    if (uDiagMode == 5) {
        // Glyph Coverage Map
        FragColor = vec4(coverageHeatmap(glyphCov), 1.0);
        return;
    }

    // uDiagMode == 6: Source vs Rendered Luminance Comparison (left=source luma, middle=abs error heatmap, right=glyph target luma)
    float renEff = clamp(normLum * (0.25 + 0.75 * dot(cell.rgb, vec3(0.2126, 0.7152, 0.0722))), 0.0, 1.0);
    if (localUv.x < 0.333) {
        FragColor = vec4(vec3(srcLuma), 1.0);
    } else if (localUv.x < 0.666) {
        float err = abs(srcLuma - normLum);
        FragColor = vec4(coverageHeatmap(clamp(err * 2.5, 0.0, 1.0)), 1.0);
    } else {
        FragColor = vec4(vec3(renEff), 1.0);
    }
}
