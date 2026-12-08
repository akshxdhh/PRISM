#version 460 core

in vec2 vTexCoord;
layout(location = 0) out vec4 FragColor;
layout(location = 1) out vec4 DiagColor;

uniform sampler2D uVideoTex;
uniform sampler2D uGlyphLutTex;
uniform sampler2D uPrevCellGridTex;
uniform sampler2D uPrevDiagGridTex;

uniform vec2 uGridSize;
uniform vec2 uVideoSize;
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
uniform float uTemporalStability; // [0, 1] motion-aware hysteresis strength

vec3 srgbToLinear(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    vec3 lo = c / 12.92;
    vec3 hi = pow((c + 0.055) / 1.055, vec3(2.4));
    return mix(lo, hi, step(vec3(0.04045), c));
}

vec3 linearToSrgb(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
    return mix(lo, hi, step(vec3(0.0031308), c));
}

float linearLuminance(vec3 linRgb) {
    return dot(linRgb, vec3(0.2126, 0.7152, 0.0722));
}

// Perceptual tone grading in linear light + hue-preserving highlight compression & shadow detail preservation
vec3 gradeLinearToSrgb(vec3 linRgb, out float outPercepLuma) {
    float linY = max(linearLuminance(linRgb), 0.0);
    // Exact IEC sRGB display lightness aligns perceptual tonal separation cleanly across shadows..highlights
    float p = (linY <= 0.0031308) ? (linY * 12.92) : (1.055 * pow(linY, 1.0 / 2.4) - 0.055);

    // Brightness offset & mid-pivot contrast curve
    p = (p - 0.46) * uContrast + 0.46 + uBrightness;
    p = max(p, 0.0);

    // Normalized highlight shoulder above 0.80 preserves gradient separation & hue while reaching full 1.0 at peak white
    if (p > 0.80) {
        const float normNorm = 1.0 / tanh(0.20 / 0.28);
        p = 0.80 + 0.20 * min(1.0, tanh((p - 0.80) / 0.28) * normNorm);
    }
    p = clamp(p, 0.0, 1.0);

    // Shadow detail lift (starts above true night-black sky >0.032 so dark coats/hair gain clarity without speckling pure night voids)
    float shadowMask = smoothstep(0.032, 0.082, p) * (1.0 - smoothstep(0.10, 0.30, p));
    p = clamp(p + 0.034 * shadowMask, 0.0, 1.0);

    // Gamma adjustment
    float invGamma = 1.0 / max(uGamma, 0.2);
    p = pow(p, invGamma);
    outPercepLuma = clamp(p, 0.0, 1.0);

    // Hue-preserving luminance scale in linear light
    float targetLinY = (outPercepLuma <= 0.04045)
        ? (outPercepLuma / 12.92)
        : pow((outPercepLuma + 0.055) / 1.055, 2.4);
    vec3 gradedLin = (linY > 1e-4)
        ? (linRgb * (targetLinY / linY))
        : vec3(targetLinY);

    // Linear-light saturation adjustment around true targetLinY
    gradedLin = max(mix(vec3(targetLinY), gradedLin, uSaturation), vec3(0.0));

    // Uniform peak compression if saturated highlights exceed 1.0 (protects hue from channel clipping)
    float peak = max(gradedLin.r, max(gradedLin.g, gradedLin.b));
    if (peak > 1.0) {
        gradedLin /= peak;
    }

    return linearToSrgb(gradedLin);
}

float samplePercepLuma(vec2 uv) {
    vec3 srgb = texture(uVideoTex, clamp(uv, 0.0, 1.0)).rgb;
    float pLuma = 0.0;
    gradeLinearToSrgb(srgbToLinear(srgb), pLuma);
    return pLuma;
}

float bayer4x4(ivec2 cellCoord) {
    const float kBayer[16] = float[16](
         0.0,  8.0,  2.0, 10.0,
        12.0,  4.0, 14.0,  6.0,
         3.0, 11.0,  1.0,  9.0,
        15.0,  7.0, 13.0,  5.0
    );
    int idx = (cellCoord.y & 3) * 4 + (cellCoord.x & 3);
    return (kBayer[idx] + 0.5) / 16.0 - 0.5;
}

float scoreGlyphV11(
    int idx,
    float targetDensity,
    float cellBm[12],
    float normCellBm[12],
    vec4 tZones0,        // TL, TR, ML, MR
    vec2 tZones1,        // BL, BR
    vec4 tOrient,        // hEdge, vEdge, diagSlash, diagBackslash
    float tLocalContrast,
    float wLum,
    float wShape,
    float wStructShape,
    float wOrient,
    float wContrast,
    float wUniformity
) {
    vec4 m1 = texelFetch(uGlyphLutTex, ivec2(idx, 1), 0);
    // Row 1: (normVisualDensity, normLuminance, normInkCoverage, rawInkCoverage)
    float gNormLum = m1.y;
    float gNormInk = m1.z;

    float lumDiff = 0.58 * abs(gNormLum - targetDensity) + 0.42 * abs(gNormInk - targetDensity);
    float lumErr = wLum * (lumDiff + 0.20 * lumDiff * lumDiff);

    // Prevent blank space from overtaking textured dark shadows once targetDensity exits pitch-black floor
    if (gNormLum <= 0.001 && targetDensity > 0.042) {
        return 10.0;
    }

    vec4 m2 = texelFetch(uGlyphLutTex, ivec2(idx, 2), 0);
    vec4 m3 = texelFetch(uGlyphLutTex, ivec2(idx, 3), 0);
    vec4 m4 = texelFetch(uGlyphLutTex, ivec2(idx, 4), 0);

    // Mean-centered 2x3 spatial zone error (matches mean-centered tZones0/tZones1 cleanly)
    float gZoneMean = (m2.x + m2.y + m2.z + m2.w + m3.x + m3.y) * (1.0 / 6.0);
    float zErr = (
        abs((m2.x - gZoneMean) - tZones0.x) + abs((m2.y - gZoneMean) - tZones0.y) +
        abs((m2.z - gZoneMean) - tZones0.z) + abs((m2.w - gZoneMean) - tZones0.w) +
        abs((m3.x - gZoneMean) - tZones1.x) + abs((m3.y - gZoneMean) - tZones1.y)
    ) * (1.0 / 6.0);

    // Mean-centered 3x4 spatial shape + contrast-normalized structure matching (Rows 5, 6, 7)
    // Using mean-centered profiles prevents asymmetrical letters ('C','L','q','p') from winning on flat gradients,
    // while contrast-normalized matching captures sharp edges/eyes/mullions across all brightness levels!
    float bmShapeErr = 0.0;
    float bmStructErr = 0.0;
    if (wShape > 0.005 || wStructShape > 0.005) {
        vec4 r5 = texelFetch(uGlyphLutTex, ivec2(idx, 5), 0);
        vec4 r6 = texelFetch(uGlyphLutTex, ivec2(idx, 6), 0);
        vec4 r7 = texelFetch(uGlyphLutTex, ivec2(idx, 7), 0);

        float b0  = r5.x; float b1  = r5.y; float b2  = r5.z; float b3  = r5.w;
        float b4  = r6.x; float b5  = r6.y; float b6  = r6.z; float b7  = r6.w;
        float b8  = r7.x; float b9  = r7.y; float b10 = r7.z; float b11 = r7.w;

        float gMean = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + b7 + b8 + b9 + b10 + b11) * (1.0 / 12.0);
        bmShapeErr = (
            abs((b0 - gMean) - cellBm[0]) + abs((b1 - gMean) - cellBm[1]) + abs((b2 - gMean) - cellBm[2]) +
            abs((b3 - gMean) - cellBm[3]) + abs((b4 - gMean) - cellBm[4]) + abs((b5 - gMean) - cellBm[5]) +
            abs((b6 - gMean) - cellBm[6]) + abs((b7 - gMean) - cellBm[7]) + abs((b8 - gMean) - cellBm[8]) +
            abs((b9 - gMean) - cellBm[9]) + abs((b10 - gMean) - cellBm[10]) + abs((b11 - gMean) - cellBm[11])
        ) * (1.0 / 12.0);

        if (wStructShape > 0.005) {
            float gMin = min(min(min(b0, b1), min(b2, b3)),
                             min(min(min(b4, b5), min(b6, b7)),
                                 min(min(b8, b9), min(b10, b11))));
            float gMax = max(max(max(b0, b1), max(b2, b3)),
                             max(max(max(b4, b5), max(b6, b7)),
                                 max(max(b8, b9), max(b10, b11))));
            float invSpan = 1.0 / max(gMax - gMin, 0.12);
            bmStructErr = (
                abs(clamp((b0 - gMin) * invSpan, 0.0, 1.0) - normCellBm[0]) +
                abs(clamp((b1 - gMin) * invSpan, 0.0, 1.0) - normCellBm[1]) +
                abs(clamp((b2 - gMin) * invSpan, 0.0, 1.0) - normCellBm[2]) +
                abs(clamp((b3 - gMin) * invSpan, 0.0, 1.0) - normCellBm[3]) +
                abs(clamp((b4 - gMin) * invSpan, 0.0, 1.0) - normCellBm[4]) +
                abs(clamp((b5 - gMin) * invSpan, 0.0, 1.0) - normCellBm[5]) +
                abs(clamp((b6 - gMin) * invSpan, 0.0, 1.0) - normCellBm[6]) +
                abs(clamp((b7 - gMin) * invSpan, 0.0, 1.0) - normCellBm[7]) +
                abs(clamp((b8 - gMin) * invSpan, 0.0, 1.0) - normCellBm[8]) +
                abs(clamp((b9 - gMin) * invSpan, 0.0, 1.0) - normCellBm[9]) +
                abs(clamp((b10 - gMin) * invSpan, 0.0, 1.0) - normCellBm[10]) +
                abs(clamp((b11 - gMin) * invSpan, 0.0, 1.0) - normCellBm[11])
            ) * (1.0 / 12.0);
        }
    }

    // 4-orientation edge similarity (H, V, +45 slash '/', -45 backslash '\')
    float orientErr = (
        abs(m3.z - tOrient.x) +
        abs(m3.w - tOrient.y) +
        abs(m4.x - tOrient.z) +
        abs(m4.y - tOrient.w)
    ) * 0.25;

    // Local contrast + flat-region glyph uniformity
    float contrastErr = abs(m4.w - tLocalContrast);
    float uniformPenalty = (1.0 - m4.z); // Prefer balanced smooth glyphs on low-contrast gradients

    return lumErr +
           wShape * (0.35 * zErr + 0.65 * bmShapeErr) +
           wStructShape * bmStructErr +
           wOrient * orientErr +
           wContrast * contrastErr +
           wUniformity * uniformPenalty;
}

void main() {
    vec2 cellStep = 1.0 / max(uGridSize, vec2(1.0));
    vec2 center = vec2(gl_FragCoord.x * cellStep.x, 1.0 - gl_FragCoord.y * cellStep.y);
    ivec2 cellCoord = ivec2(gl_FragCoord.xy);

    // 3x4 stratified sub-cell sampling (12 area taps matching GlyphAtlas 3x4 geometry 1:1)
    const float xs[3] = float[3](-0.333333, 0.0, 0.333333);
    const float ys[4] = float[4](-0.375, -0.125, 0.125, 0.375);

    vec3 sumLinRgb = vec3(0.0);
    float rawSubLuma[12];
    float cellBm[12];

    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 3; ++c) {
            vec2 uv = clamp(center + vec2(xs[c], ys[r]) * cellStep, 0.0, 1.0);
            vec3 srgb = texture(uVideoTex, uv).rgb;
            vec3 lin = srgbToLinear(srgb);
            sumLinRgb += lin;
            rawSubLuma[r * 3 + c] = clamp(linearLuminance(lin), 0.0, 1.0);
            float pLum = 0.0;
            gradeLinearToSrgb(lin, pLum);
            cellBm[r * 3 + c] = pLum;
        }
    }

    vec3 meanLinRgb = sumLinRgb * (1.0 / 12.0);
    float rawMeanLuma = clamp(linearLuminance(meanLinRgb), 0.0, 1.0);

    // 4 outer boundary samples for clean inter-cell Sobel edge continuity (thin object contours)
    float lOutTop   = samplePercepLuma(center + vec2( 0.0, -0.58 * cellStep.y));
    float lOutBot   = samplePercepLuma(center + vec2( 0.0,  0.58 * cellStep.y));
    float lOutLeft  = samplePercepLuma(center + vec2(-0.58 * cellStep.x,  0.0));
    float lOutRight = samplePercepLuma(center + vec2( 0.58 * cellStep.x,  0.0));

    float bmMin = 1.0;
    float bmMax = 0.0;
    float bmMean = 0.0;
    for (int k = 0; k < 12; ++k) {
        bmMin = min(bmMin, cellBm[k]);
        bmMax = max(bmMax, cellBm[k]);
        bmMean += cellBm[k];
    }
    bmMean *= (1.0 / 12.0);
    float localContrast = clamp(bmMax - bmMin, 0.0, 1.0);

    // Detail unsharp contrast adjustment computed safely against area-averaged surround
    float outMean = 0.25 * (lOutTop + lOutBot + lOutLeft + lOutRight);
    float centerBlock = 0.25 * (cellBm[4] + cellBm[5] + cellBm[7] + cellBm[8]);
    float unsharpBoost = (bmMean - outMean) * (0.45 * uDetail) + (centerBlock - bmMean) * (0.35 * uDetail);

    float gradedCellLuma = 0.0;
    vec3 avgRgb = gradeLinearToSrgb(meanLinRgb, gradedCellLuma);
    float enhancedDensity = clamp(bmMean + unsharpBoost, 0.0, 1.0);

    // Sub-cell 2x3 spatial zones (TL, TR, ML, MR, BL, BR) matching GlyphMetrics::zones
    float zTL = 0.25 * (cellBm[0] + 0.5 * cellBm[1] + cellBm[3] + 0.5 * cellBm[4]) / 0.75;
    float zTR = 0.25 * (0.5 * cellBm[1] + cellBm[2] + 0.5 * cellBm[4] + cellBm[5]) / 0.75;
    float zML = 0.5  * (0.5 * (cellBm[3] + 0.5 * cellBm[4]) + 0.5 * (cellBm[6] + 0.5 * cellBm[7])) / 0.75;
    float zMR = 0.5  * (0.5 * (0.5 * cellBm[4] + cellBm[5]) + 0.5 * (0.5 * cellBm[7] + cellBm[8])) / 0.75;
    float zBL = 0.25 * (cellBm[6] + 0.5 * cellBm[7] + cellBm[9] + 0.5 * cellBm[10]) / 0.75;
    float zBR = 0.25 * (0.5 * cellBm[7] + cellBm[8] + 0.5 * cellBm[10] + cellBm[11]) / 0.75;
    vec4 tZones0 = clamp(vec4(zTL, zTR, zML, zMR), 0.0, 1.0);
    vec2 tZones1 = clamp(vec2(zBL, zBR), 0.0, 1.0);

    // Multi-directional Sobel gradients from 3x4 grid + outer border context
    float gxInt = ((cellBm[2] + cellBm[5] + cellBm[8] + cellBm[11]) -
                   (cellBm[0] + cellBm[3] + cellBm[6] + cellBm[9])) * 0.25;
    float gxMid = abs((cellBm[1] + cellBm[4] + cellBm[7] + cellBm[10]) * 0.25 -
                      0.5 * ((cellBm[0] + cellBm[3] + cellBm[6] + cellBm[9]) * 0.25 +
                             (cellBm[2] + cellBm[5] + cellBm[8] + cellBm[11]) * 0.25));
    float gxExt = 0.5 * (lOutRight - lOutLeft);
    float gxSigned = 0.65 * gxInt + 0.35 * gxExt;
    float vEdgeRaw = max(abs(gxSigned), gxMid * 1.4);

    float row0 = (cellBm[0] + cellBm[1] + cellBm[2]) / 3.0;
    float row1 = (cellBm[3] + cellBm[4] + cellBm[5]) / 3.0;
    float row2 = (cellBm[6] + cellBm[7] + cellBm[8]) / 3.0;
    float row3 = (cellBm[9] + cellBm[10] + cellBm[11]) / 3.0;
    float gySigned = 0.65 * ((row2 + row3 - row0 - row1) * 0.5) + 0.35 * (0.5 * (lOutBot - lOutTop));
    float gyMid = abs(0.5 * (row1 + row2) - 0.5 * (row0 + row3));
    float hEdgeRaw = max(abs(gySigned), gyMid * 1.4);

    float diagSlashRaw = 0.70710678 * abs(gxSigned + gySigned);
    float diagBackRaw  = 0.70710678 * abs(gxSigned - gySigned);

    // Smooth gain-normalized orientation vector (prevents edge amplification from overwhelming tonal values)
    float edgeGain = clamp(uEdgeSensitivity, 0.0, 2.0) * 1.65;
    vec4 tOrient = clamp(vec4(hEdgeRaw, vEdgeRaw, diagSlashRaw, diagBackRaw) * edgeGain, 0.0, 1.0);
    // Soft knee on directional energy
    tOrient = tOrient / (0.65 + 0.35 * tOrient);
    float sobelMag = clamp(length(vec2(gxSigned, gySigned)) * edgeGain, 0.0, 1.0);

    // Local contrast-normalized sub-cell bitmap (critical for matching thin strokes against bright/dark backgrounds)
    float edgeGate = smoothstep(0.03, 0.18, max(localContrast, sobelMag));
    float invCellSpan = 1.0 / max(bmMax - bmMin, 0.06);
    float normCellBm[12];
    float centeredCellBm[12];
    for (int k = 0; k < 12; ++k) {
        normCellBm[k] = clamp((cellBm[k] - bmMin) * invCellSpan, 0.0, 1.0);
        centeredCellBm[k] = cellBm[k] - bmMean;
    }

    // Mean-centered 2x3 zones (relative deviation from cell mean) to pair cleanly with centered bitmap
    float zMean = (zTL + zTR + zML + zMR + zBL + zBR) / 6.0;
    tZones0 = vec4(zTL - zMean, zTR - zMean, zML - zMean, zMR - zMean);
    tZones1 = vec2(zBL - zMean, zBR - zMean);

    // Subtle static Bayer micro-dither ONLY in smooth gradients to eliminate repeating character stripes
    // (disabled in pitch black < 0.015 and strong edges so dark scenes & sharp contours remain crisp)
    float flatMask = (1.0 - edgeGate) * smoothstep(0.015, 0.055, enhancedDensity);
    float targetDensity = clamp(enhancedDensity + bayer4x4(cellCoord) * (0.045 * flatMask), 0.0, 1.0);

    // Normalized feature weights:
    // - Smooth regions rely on calibrated luminance/ink + brightness-invariant uniformity (zero low-brightness bias)
    // - Textured/edge regions engage full 2x3 + 3x4 structural bitmap, 4-way Sobel orientation, and local contrast
    float tLocalContrast = clamp(localContrast * 1.4, 0.0, 1.0);
    float wLum = mix(0.92, 0.34, edgeGate);
    float wShape = 0.42 * edgeGate;
    float wStructShape = (0.34 + 0.24 * uDetail) * edgeGate;
    float wOrient = (0.16 + 0.28 * sobelMag) * clamp(uEdgeSensitivity, 0.0, 2.0) * edgeGate;
    float wContrast = 0.12 * edgeGate;
    float wUniformity = 0.12 * flatMask;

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
        bestScore = scoreGlyphV11(
            centerIdx, targetDensity, centeredCellBm, normCellBm, tZones0, tZones1, tOrient,
            tLocalContrast, wLum, wShape, wStructShape, wOrient, wContrast, wUniformity
        );

        // Tier-scaled symmetric outward search; Quality/Ultra evaluate all eligible structural candidates
        int maxScan = (uQualityTier == 0) ? 26 : ((uQualityTier == 1) ? 48 : uGlyphCount);

        for (int step = 1; step <= maxScan; ++step) {
            int idx = centerIdx - step;
            if (idx < 0) break;
            vec4 m1 = texelFetch(uGlyphLutTex, ivec2(idx, 1), 0);
            float minLumLowerBound = wLum * (0.58 * max(0.0, targetDensity - m1.y) + 0.42 * max(0.0, targetDensity - m1.z)) * 0.85;
            if (uQualityTier <= 1 && minLumLowerBound >= bestScore) {
                break;
            }
            float s = scoreGlyphV11(
                idx, targetDensity, centeredCellBm, normCellBm, tZones0, tZones1, tOrient,
                tLocalContrast, wLum, wShape, wStructShape, wOrient, wContrast, wUniformity
            );
            if (s < bestScore) {
                bestScore = s;
                bestIndex = idx;
            }
        }

        for (int step = 1; step <= maxScan; ++step) {
            int idx = centerIdx + step;
            if (idx >= uGlyphCount) break;
            vec4 m1 = texelFetch(uGlyphLutTex, ivec2(idx, 1), 0);
            float minLumLowerBound = wLum * (0.58 * max(0.0, m1.y - targetDensity) + 0.42 * max(0.0, m1.z - targetDensity)) * 0.85;
            if (uQualityTier <= 1 && minLumLowerBound >= bestScore) {
                break;
            }
            float s = scoreGlyphV11(
                idx, targetDensity, centeredCellBm, normCellBm, tZones0, tZones1, tOrient,
                tLocalContrast, wLum, wShape, wStructShape, wOrient, wContrast, wUniformity
            );
            if (s < bestScore) {
                bestScore = s;
                bestIndex = idx;
            }
        }
    }

    // Motion-aware temporal stabilization: suppresses random flicker in static areas while immediately releasing fast motion
    if (uHasPrevGrid != 0 && uQualityTier > 0 && uTemporalStability > 0.01) {
        vec4 prevData = texelFetch(uPrevCellGridTex, cellCoord, 0);
        vec4 prevDiag = texelFetch(uPrevDiagGridTex, cellCoord, 0);

        float colorDelta = length(avgRgb - prevData.rgb);
        float lumaDelta  = abs(rawMeanLuma - prevDiag.x);
        float edgeDelta  = abs(sobelMag - prevDiag.y);
        float motionMetric = max(colorDelta * 1.6, max(lumaDelta * 1.8, edgeDelta * 1.25));

        float staticConfidence = (1.0 - smoothstep(0.022, 0.095, motionMetric)) * uTemporalStability;
        if (staticConfidence > 0.02) {
            avgRgb = mix(avgRgb, prevData.rgb, staticConfidence * 0.30);
            int prevIdx = clamp(int(prevData.a + 0.5), 0, max(uGlyphCount - 1, 0));
            if (prevIdx != bestIndex) {
                float prevScore = scoreGlyphV11(
                    prevIdx, targetDensity, centeredCellBm, normCellBm, tZones0, tZones1, tOrient,
                    tLocalContrast, wLum, wShape, wStructShape, wOrient, wContrast, wUniformity
                );
                float hysteresisMargin = 0.032 * staticConfidence;
                if (bestScore >= prevScore - hysteresisMargin) {
                    bestIndex = prevIdx;
                }
            }
        }
    }

    float srgbSourceLuma = clamp(dot(linearToSrgb(meanLinRgb), vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
    FragColor = vec4(avgRgb, float(bestIndex));
    DiagColor = vec4(srgbSourceLuma, sobelMag, clamp(vEdgeRaw * edgeGain, 0.0, 1.0), clamp(hEdgeRaw * edgeGain, 0.0, 1.0));
}
