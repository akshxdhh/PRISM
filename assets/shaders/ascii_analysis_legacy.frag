#version 460 core

in vec2 vTexCoord;
layout(location = 0) out vec4 FragColor;
layout(location = 1) out vec4 DiagColor;

uniform sampler2D uVideoTex;
uniform sampler2D uGlyphLutTex;
uniform sampler2D uPrevCellGridTex;

uniform vec2 uGridSize;
uniform int uGlyphCount;
uniform int uHasPrevGrid;
uniform int uQualityTier;         // 0=Performance, 1=Balanced, 2=Quality, 3=Ultra

// Visual quality & color grading uniforms
uniform float uBrightness;
uniform float uContrast;
uniform float uGamma;
uniform float uSaturation;
uniform float uDetail;            // [0, 1] sharpening + local contrast + texture awareness
uniform float uEdgeSensitivity;   // [0, 2] Sobel edge + orientation weight
uniform float uTemporalStability; // [0, 1] hysteresis strength

float luminance(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

vec3 gradeColor(vec3 c) {
    // Contrast around midtone + brightness offset
    vec3 graded = (c - 0.5) * uContrast + 0.5 + uBrightness;

    // Preserve highlight separation via soft shoulder above 0.85
    vec3 shoulder = 0.85 + 0.15 * tanh(max(graded - 0.85, 0.0) / 0.25);
    graded = mix(clamp(graded, 0.0, 1.0), shoulder, step(vec3(0.85), graded));
    graded = clamp(graded, 0.0, 1.0);

    // Gamma correction
    float invGamma = 1.0 / max(uGamma, 0.2);
    graded = pow(graded, vec3(invGamma));

    // Rec.709 saturation
    float l = luminance(graded);
    graded = clamp(mix(vec3(l), graded, uSaturation), 0.0, 1.0);
    return graded;
}

vec3 sampleGraded(vec2 uv) {
    return gradeColor(texture(uVideoTex, clamp(uv, 0.0, 1.0)).rgb);
}

float scoreGlyph(
    int idx,
    float targetDensity,
    vec4 targetQuads,
    float targetHEdge,
    float targetVEdge,
    float targetDiag,
    float targetSpread,
    float shapeWeight,
    float orientWeight,
    float textureWeight
) {
    vec4 m1 = texelFetch(uGlyphLutTex, ivec2(idx, 1), 0);
    float gDensity = m1.x;
    float gInk = m1.z;

    float densityErr = abs(gDensity - targetDensity) + 0.16 * abs(gInk - targetDensity);

    float shapeErr = 0.0;
    if (shapeWeight > 0.005) {
        vec4 gQuads = texelFetch(uGlyphLutTex, ivec2(idx, 2), 0);
        shapeErr = length(gQuads - targetQuads) * 0.45;
    }

    float orientErr = 0.0;
    float texErr = 0.0;
    if (orientWeight > 0.005 || textureWeight > 0.005) {
        vec4 m3 = texelFetch(uGlyphLutTex, ivec2(idx, 3), 0);
        orientErr = (abs(m3.x - targetHEdge) + abs(m3.y - targetVEdge)) * 0.35 +
                    abs(m3.z - targetDiag) * 0.22;
        texErr = abs(m3.w - targetSpread);
    }

    return densityErr + shapeWeight * shapeErr + orientWeight * orientErr + textureWeight * texErr;
}

void main() {
    vec2 cellStep = 1.0 / max(uGridSize, vec2(1.0));
    vec2 center = vec2(gl_FragCoord.x * cellStep.x, 1.0 - gl_FragCoord.y * cellStep.y);

    // 3x3 neighborhood around cell center (0.45 * cellStep gives tight sub-cell Sobel & texture sampling)
    vec2 d = cellStep * 0.45;
    vec3 c00 = sampleGraded(center + vec2(-d.x, -d.y));
    vec3 c01 = sampleGraded(center + vec2( 0.0, -d.y));
    vec3 c02 = sampleGraded(center + vec2( d.x, -d.y));
    vec3 c10 = sampleGraded(center + vec2(-d.x,  0.0));
    vec3 c11 = sampleGraded(center);
    vec3 c12 = sampleGraded(center + vec2( d.x,  0.0));
    vec3 c20 = sampleGraded(center + vec2(-d.x,  d.y));
    vec3 c21 = sampleGraded(center + vec2( 0.0,  d.y));
    vec3 c22 = sampleGraded(center + vec2( d.x,  d.y));

    vec3 localMeanRgb = (c00 + c01 + c02 + c10 + c11 + c12 + c20 + c21 + c22) / 9.0;
    // Unsharp-mask sharpening controlled by Detail slider
    vec3 sharpenedRgb = clamp(c11 + (uDetail * 1.45) * (c11 - localMeanRgb), 0.0, 1.0);
    vec3 avgRgb = mix(localMeanRgb, sharpenedRgb, 0.55);

    float l00 = luminance(c00);
    float l01 = luminance(c01);
    float l02 = luminance(c02);
    float l10 = luminance(c10);
    float l11 = luminance(c11);
    float l12 = luminance(c12);
    float l20 = luminance(c20);
    float l21 = luminance(c21);
    float l22 = luminance(c22);

    // 3x3 Sobel edge detection
    float gx = (l02 + 2.0 * l12 + l22) - (l00 + 2.0 * l10 + l20);
    float gy = (l20 + 2.0 * l21 + l22) - (l00 + 2.0 * l01 + l02);
    float sobelMag = clamp(length(vec2(gx, gy)) * 0.45 * uEdgeSensitivity, 0.0, 1.0);

    // Sub-cell 2x2 quadrants derived from the already-fetched 3x3 luminance block (0 extra texture fetches)
    float qTL = 0.25 * (l00 + l01 + l10 + l11);
    float qTR = 0.25 * (l01 + l02 + l11 + l12);
    float qBL = 0.25 * (l10 + l11 + l20 + l21);
    float qBR = 0.25 * (l11 + l12 + l21 + l22);
    vec4 rawQuads = vec4(qTL, qTR, qBL, qBR);

    float localMin = min(l11, min(min(min(l00, l02), min(l20, l22)), min(min(l01, l21), min(l10, l12))));
    float localMax = max(l11, max(max(max(l00, l02), max(l20, l22)), max(max(l01, l21), max(l10, l12))));
    float localContrast = localMax - localMin;
    float localMean = (l00 + l01 + l02 + l10 + l11 + l12 + l20 + l21 + l22) / 9.0;

    // Local texture variance
    float localVar = (
        (l00 - localMean) * (l00 - localMean) +
        (l01 - localMean) * (l01 - localMean) +
        (l02 - localMean) * (l02 - localMean) +
        (l10 - localMean) * (l10 - localMean) +
        (l11 - localMean) * (l11 - localMean) +
        (l12 - localMean) * (l12 - localMean) +
        (l20 - localMean) * (l20 - localMean) +
        (l21 - localMean) * (l21 - localMean) +
        (l22 - localMean) * (l22 - localMean)
    ) / 9.0;
    float textureEnergy = clamp(sqrt(localVar) * 3.2, 0.0, 1.0);

    // Local contrast enhancement (noise-gated so flat shadows stay clean)
    float noiseGate = smoothstep(0.025, 0.14, localContrast);
    float contrastStretch = clamp((luminance(avgRgb) - localMean) * (1.25 + 1.35 * uDetail) + localMean, 0.0, 1.0);
    float targetDensity = mix(luminance(avgRgb), contrastStretch, (0.35 + 0.40 * uDetail) * noiseGate);

    // Shadow & highlight preservation curve
    float shadowToe = smoothstep(0.012, 0.052, targetDensity);
    float highlightCurve = 1.0 - exp(-1.95 * targetDensity);
    float normHighlight = highlightCurve / (1.0 - exp(-1.95));
    targetDensity = clamp(mix(targetDensity, normHighlight, 0.30) * shadowToe, 0.0, 1.0);

    float qMean = dot(rawQuads, vec4(0.25));
    float edgeAmp = 1.15 + 0.85 * uEdgeSensitivity;
    vec4 targetQuads = clamp(rawQuads + (rawQuads - qMean) * (edgeAmp * noiseGate), 0.0, 1.0);

    float targetHEdge = clamp(abs(gy) * 0.45 * uEdgeSensitivity, 0.0, 1.0);
    float targetVEdge = clamp(abs(gx) * 0.45 * uEdgeSensitivity, 0.0, 1.0);
    float targetDiag = clamp(((qTL + qBR) - (qTR + qBL)) * 1.8 * uEdgeSensitivity, -1.0, 1.0);
    float targetSpread = clamp(max(sobelMag, textureEnergy * 0.85), 0.0, 1.0);

    float shapeWeight = (0.35 + 0.35 * uDetail) * noiseGate;
    float orientWeight = (0.28 + 0.32 * sobelMag) * clamp(uEdgeSensitivity, 0.0, 2.0) * noiseGate;
    float textureWeight = (0.10 + 0.22 * uDetail) * noiseGate;

    int bestIndex = 0;
    float bestScore = 1e9;

    if (uGlyphCount > 0) {
        int lo = 0;
        int hi = uGlyphCount - 1;
        while (lo < hi) {
            int mid = (lo + hi) >> 1;
            float dMid = texelFetch(uGlyphLutTex, ivec2(mid, 1), 0).x;
            if (dMid < targetDensity) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }

        int centerIdx = lo;
        bestIndex = centerIdx;
        bestScore = scoreGlyph(
            centerIdx,
            targetDensity,
            targetQuads,
            targetHEdge,
            targetVEdge,
            targetDiag,
            targetSpread,
            shapeWeight,
            orientWeight,
            textureWeight
        );

        int maxScan = (uQualityTier == 0) ? 18 : uGlyphCount;
        for (int step = 1; step <= maxScan; ++step) {
            int idx = centerIdx - step;
            if (idx < 0) {
                break;
            }
            vec4 m1 = texelFetch(uGlyphLutTex, ivec2(idx, 1), 0);
            if ((targetDensity - m1.x) >= bestScore && m1.x <= targetDensity) {
                break;
            }
            float minPossible = abs(m1.x - targetDensity) + 0.16 * abs(m1.z - targetDensity);
            if (minPossible < bestScore) {
                float s = scoreGlyph(
                    idx,
                    targetDensity,
                    targetQuads,
                    targetHEdge,
                    targetVEdge,
                    targetDiag,
                    targetSpread,
                    shapeWeight,
                    orientWeight,
                    textureWeight
                );
                if (s < bestScore) {
                    bestScore = s;
                    bestIndex = idx;
                }
            }
        }

        for (int step = 1; step <= maxScan; ++step) {
            int idx = centerIdx + step;
            if (idx >= uGlyphCount) {
                break;
            }
            vec4 m1 = texelFetch(uGlyphLutTex, ivec2(idx, 1), 0);
            if ((m1.x - targetDensity) >= bestScore && m1.x >= targetDensity) {
                break;
            }
            float minPossible = abs(m1.x - targetDensity) + 0.16 * abs(m1.z - targetDensity);
            if (minPossible < bestScore) {
                float s = scoreGlyph(
                    idx,
                    targetDensity,
                    targetQuads,
                    targetHEdge,
                    targetVEdge,
                    targetDiag,
                    targetSpread,
                    shapeWeight,
                    orientWeight,
                    textureWeight
                );
                if (s < bestScore) {
                    bestScore = s;
                    bestIndex = idx;
                }
            }
        }
    }

    if (uHasPrevGrid != 0 && uQualityTier > 0 && uTemporalStability > 0.01) {
        vec4 prevData = texelFetch(uPrevCellGridTex, ivec2(gl_FragCoord.xy), 0);
        float colorDelta = length(avgRgb - prevData.rgb);
        float staticConfidence = (1.0 - smoothstep(0.02, 0.11, colorDelta)) * uTemporalStability;

        if (staticConfidence > 0.02) {
            avgRgb = mix(avgRgb, prevData.rgb, staticConfidence * 0.42);
            int prevIdx = clamp(int(prevData.a + 0.5), 0, max(uGlyphCount - 1, 0));
            if (prevIdx != bestIndex) {
                float prevScore = scoreGlyph(
                    prevIdx,
                    targetDensity,
                    targetQuads,
                    targetHEdge,
                    targetVEdge,
                    targetDiag,
                    targetSpread,
                    shapeWeight,
                    orientWeight,
                    textureWeight
                );
                float hysteresisMargin = 0.048 * staticConfidence;
                if (bestScore >= prevScore - hysteresisMargin) {
                    bestIndex = prevIdx;
                }
            }
        }
    }

    float rawCenterLum = luminance(texture(uVideoTex, clamp(center, 0.0, 1.0)).rgb);
    FragColor = vec4(avgRgb, float(bestIndex));
    DiagColor = vec4(rawCenterLum, sobelMag, clamp(abs(gx) * 0.45 * uEdgeSensitivity, 0.0, 1.0), clamp(abs(gy) * 0.45 * uEdgeSensitivity, 0.0, 1.0));
}
