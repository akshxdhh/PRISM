#version 460 core

layout(location = 0) in vec2 aQuadPos;  // [0, 1] unit quad
layout(location = 1) in vec2 aQuadUV;   // [0, 1]

uniform sampler2D uCellGridTex;
uniform sampler2D uGlyphLutTex;

uniform int uGridCols;
uniform int uGridRows;
uniform vec2 uViewportSize;
uniform vec2 uContentSize;
uniform int uFitToWindow;
uniform float uCharSpacing;
uniform float uCharScale;
uniform float uGlyphAspect;
uniform int uUseLegacy;

out vec2 vGlyphUV;
out vec3 vCellColor;
out float vGlyphRawInk;

void main() {
    int col = gl_InstanceID % uGridCols;
    int row = gl_InstanceID / uGridCols;

    vec4 cellData = texelFetch(uCellGridTex, ivec2(col, row), 0);
    int glyphIndex = int(cellData.a + 0.5);
    vec4 uvBounds = texelFetch(uGlyphLutTex, ivec2(glyphIndex, 0), 0);
    vec4 m1 = texelFetch(uGlyphLutTex, ivec2(glyphIndex, 1), 0);

    // Compute fitted content rectangle in normalized [0, 1] viewport coordinates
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
    vec2 cellNormSize = contentNormSize / vec2(float(uGridCols), float(uGridRows));

    // Zero overlap: spacing >= 1.0 shrinks rendered glyph inside its cell step;
    // lock glyph quad pixel aspect ratio strictly to uGlyphAspect so characters never stretch.
    float fillRatio = (uUseLegacy != 0)
        ? clamp(1.0 / max(uCharSpacing, 0.5), 0.55, 1.20)
        : clamp(1.0 / max(uCharSpacing, 1.0), 0.62, 1.00);

    vec2 glyphNormSize;
    if (uUseLegacy != 0 || uGlyphAspect <= 0.0 || uViewportSize.x <= 0.0 || uViewportSize.y <= 0.0) {
        glyphNormSize = cellNormSize * fillRatio;
    } else {
        vec2 cellPx = cellNormSize * uViewportSize * fillRatio;
        float curAspect = cellPx.x / max(cellPx.y, 1e-4);
        vec2 glyphPx = cellPx;
        if (curAspect > uGlyphAspect) {
            glyphPx.x = cellPx.y * uGlyphAspect;
        } else {
            glyphPx.y = cellPx.x / uGlyphAspect;
        }
        glyphNormSize = glyphPx / uViewportSize;
    }

    vec2 cellCenter = contentOrigin + (vec2(float(col), float(row)) + 0.5) * cellNormSize;
    vec2 normPos = cellCenter + (aQuadPos - 0.5) * glyphNormSize;

    // Convert [0, 1] viewport coords to OpenGL NDC [-1, 1]
    vec2 ndc = normPos * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);

    // Top of quad (aQuadPos.y = 1) samples uvBounds.y (top of GDI bitmap = uvMinY);
    // Bottom of quad (aQuadPos.y = 0) samples uvBounds.w (bottom = uvMaxY).
    vGlyphUV = vec2(
        mix(uvBounds.x, uvBounds.z, aQuadUV.x),
        mix(uvBounds.w, uvBounds.y, aQuadUV.y)
    );
    vCellColor = cellData.rgb;
    vGlyphRawInk = (uUseLegacy != 0) ? m1.z : m1.w;
}
