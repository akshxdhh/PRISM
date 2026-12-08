#pragma once

#include <imgui.h>

#include <cmath>

namespace prism::ui::icons {

inline void drawPrismLogo(ImDrawList* dl, ImVec2 center, float radius) {
    const ImVec2 top(center.x, center.y - radius);
    const ImVec2 bl(center.x - radius * 0.94f, center.y + radius * 0.80f);
    const ImVec2 br(center.x + radius * 0.94f, center.y + radius * 0.80f);
    const ImVec2 inner(center.x - radius * 0.10f, center.y + radius * 0.16f);

    // Stark industrial black/white prism with crisp acid-lime refracted facet (#D7FF00)
    dl->AddTriangleFilled(top, bl, inner, IM_COL32(244, 244, 240, 235));
    dl->AddTriangleFilled(top, inner, br, IM_COL32(215, 255, 0, 235));
    dl->AddTriangleFilled(bl, br, inner, IM_COL32(29, 32, 26, 255));
    dl->AddTriangle(top, br, bl, IM_COL32(244, 244, 240, 230), 1.3f);
}

inline void drawCrosshair(ImDrawList* dl, ImVec2 center, float halfLen, ImU32 color, float thickness = 1.1f) {
    dl->AddLine(ImVec2(center.x - halfLen, center.y), ImVec2(center.x + halfLen, center.y), color, thickness);
    dl->AddLine(ImVec2(center.x, center.y - halfLen), ImVec2(center.x, center.y + halfLen), color, thickness);
}

inline void drawTechGlobe(ImDrawList* dl, ImVec2 center, float radius, ImU32 color) {
    dl->AddCircle(center, radius, color, 28, 1.0f);
    dl->AddLine(ImVec2(center.x - radius, center.y), ImVec2(center.x + radius, center.y), color, 1.0f);
    dl->AddLine(ImVec2(center.x, center.y - radius), ImVec2(center.x, center.y + radius), color, 1.0f);
    dl->AddBezierCubic(
        ImVec2(center.x, center.y - radius),
        ImVec2(center.x - radius * 0.58f, center.y - radius * 0.45f),
        ImVec2(center.x - radius * 0.58f, center.y + radius * 0.45f),
        ImVec2(center.x, center.y + radius),
        color,
        1.0f
    );
    dl->AddBezierCubic(
        ImVec2(center.x, center.y - radius),
        ImVec2(center.x + radius * 0.58f, center.y - radius * 0.45f),
        ImVec2(center.x + radius * 0.58f, center.y + radius * 0.45f),
        ImVec2(center.x, center.y + radius),
        color,
        1.0f
    );
}

inline void drawCornerBrackets(ImDrawList* dl, ImVec2 minPt, ImVec2 maxPt, float armLen, ImU32 color, float thickness = 1.6f) {
    // Top-left
    dl->AddLine(minPt, ImVec2(minPt.x + armLen, minPt.y), color, thickness);
    dl->AddLine(minPt, ImVec2(minPt.x, minPt.y + armLen), color, thickness);
    // Top-right
    dl->AddLine(ImVec2(maxPt.x, minPt.y), ImVec2(maxPt.x - armLen, minPt.y), color, thickness);
    dl->AddLine(ImVec2(maxPt.x, minPt.y), ImVec2(maxPt.x, minPt.y + armLen), color, thickness);
    // Bottom-left
    dl->AddLine(ImVec2(minPt.x, maxPt.y), ImVec2(minPt.x + armLen, maxPt.y), color, thickness);
    dl->AddLine(ImVec2(minPt.x, maxPt.y), ImVec2(minPt.x, maxPt.y - armLen), color, thickness);
    // Bottom-right
    dl->AddLine(maxPt, ImVec2(maxPt.x - armLen, maxPt.y), color, thickness);
    dl->AddLine(maxPt, ImVec2(maxPt.x, maxPt.y - armLen), color, thickness);
}

inline void drawDiagonalArrow(ImDrawList* dl, ImVec2 center, float size, ImU32 color) {
    const float h = size * 0.45f;
    dl->AddLine(ImVec2(center.x - h, center.y + h), ImVec2(center.x + h, center.y - h), color, 1.6f);
    dl->AddLine(ImVec2(center.x + h, center.y - h), ImVec2(center.x + h - size * 0.45f, center.y - h), color, 1.6f);
    dl->AddLine(ImVec2(center.x + h, center.y - h), ImVec2(center.x + h, center.y - h + size * 0.45f), color, 1.6f);
}

inline void drawGear(ImDrawList* dl, ImVec2 center, float radius, ImU32 color) {
    const int teeth = 8;
    const float outerR = radius;
    const float innerR = radius * 0.72f;
    for (int i = 0; i < teeth; ++i) {
        const float angle = static_cast<float>(i) * (2.0f * 3.14159265f / static_cast<float>(teeth));
        const ImVec2 p1(center.x + std::cos(angle) * innerR, center.y + std::sin(angle) * innerR);
        const ImVec2 p2(center.x + std::cos(angle) * outerR, center.y + std::sin(angle) * outerR);
        dl->AddLine(p1, p2, color, 1.8f);
    }
    dl->AddCircle(center, innerR * 0.85f, color, 20, 1.6f);
    dl->AddCircleFilled(center, radius * 0.24f, color, 12);
}

inline void drawPlay(ImDrawList* dl, ImVec2 center, float size, ImU32 color) {
    const float halfH = size * 0.50f;
    const float leftX = center.x - size * 0.34f;
    const float rightX = center.x + size * 0.48f;
    dl->AddTriangleFilled(
        ImVec2(leftX, center.y - halfH),
        ImVec2(leftX, center.y + halfH),
        ImVec2(rightX, center.y),
        color
    );
}

inline void drawPause(ImDrawList* dl, ImVec2 center, float size, ImU32 color) {
    const float barW = size * 0.24f;
    const float halfH = size * 0.46f;
    const float gap = size * 0.15f;
    dl->AddRectFilled(
        ImVec2(center.x - gap - barW, center.y - halfH),
        ImVec2(center.x - gap, center.y + halfH),
        color,
        0.0f
    );
    dl->AddRectFilled(
        ImVec2(center.x + gap, center.y - halfH),
        ImVec2(center.x + gap + barW, center.y + halfH),
        color,
        0.0f
    );
}

inline void drawStepBackward(ImDrawList* dl, ImVec2 center, float size, ImU32 color) {
    const float halfH = size * 0.44f;
    const float barW = size * 0.16f;
    const float barX = center.x - size * 0.38f;
    dl->AddRectFilled(
        ImVec2(barX, center.y - halfH),
        ImVec2(barX + barW, center.y + halfH),
        color,
        0.0f
    );
    dl->AddTriangleFilled(
        ImVec2(center.x + size * 0.40f, center.y - halfH),
        ImVec2(center.x - size * 0.14f, center.y),
        ImVec2(center.x + size * 0.40f, center.y + halfH),
        color
    );
}

inline void drawStepForward(ImDrawList* dl, ImVec2 center, float size, ImU32 color) {
    const float halfH = size * 0.44f;
    const float barW = size * 0.16f;
    const float barX = center.x + size * 0.22f;
    dl->AddRectFilled(
        ImVec2(barX, center.y - halfH),
        ImVec2(barX + barW, center.y + halfH),
        color,
        0.0f
    );
    dl->AddTriangleFilled(
        ImVec2(center.x - size * 0.40f, center.y - halfH),
        ImVec2(center.x - size * 0.40f, center.y + halfH),
        ImVec2(center.x + size * 0.14f, center.y),
        color
    );
}

inline void drawUploadBox(ImDrawList* dl, ImVec2 center, float radius, ImU32 color) {
    dl->AddRect(
        ImVec2(center.x - radius, center.y - radius * 0.72f),
        ImVec2(center.x + radius, center.y + radius * 0.72f),
        color,
        2.0f,
        0,
        1.5f
    );
    const float arrowTop = center.y - radius * 0.34f;
    const float arrowBot = center.y + radius * 0.34f;
    dl->AddLine(ImVec2(center.x, arrowBot), ImVec2(center.x, arrowTop), color, 1.8f);
    dl->AddLine(ImVec2(center.x, arrowTop), ImVec2(center.x - radius * 0.28f, arrowTop + radius * 0.28f), color, 1.8f);
    dl->AddLine(ImVec2(center.x, arrowTop), ImVec2(center.x + radius * 0.28f, arrowTop + radius * 0.28f), color, 1.8f);
}

inline void drawWindowMinimize(ImDrawList* dl, ImVec2 center, float halfSpan, ImU32 color) {
    dl->AddLine(
        ImVec2(center.x - halfSpan, center.y + 3.0f),
        ImVec2(center.x + halfSpan, center.y + 3.0f),
        color,
        1.5f
    );
}

inline void drawWindowMaximize(ImDrawList* dl, ImVec2 center, float halfSpan, ImU32 color, bool isMaximized) {
    if (!isMaximized) {
        dl->AddRect(
            ImVec2(center.x - halfSpan, center.y - halfSpan),
            ImVec2(center.x + halfSpan, center.y + halfSpan),
            color,
            0.0f,
            0,
            1.4f
        );
    } else {
        const float backOff = 2.0f;
        const float boxSpan = halfSpan - 1.2f;
        dl->AddRect(
            ImVec2(center.x - boxSpan + backOff, center.y - boxSpan - backOff),
            ImVec2(center.x + boxSpan + backOff, center.y + boxSpan - backOff),
            color,
            0.0f,
            0,
            1.3f
        );
        dl->AddRectFilled(
            ImVec2(center.x - boxSpan - backOff + 1.0f, center.y - boxSpan + backOff - 1.0f),
            ImVec2(center.x + boxSpan - backOff + 1.0f, center.y + boxSpan + backOff - 1.0f),
            IM_COL32(20, 22, 19, 255)
        );
        dl->AddRect(
            ImVec2(center.x - boxSpan - backOff + 1.0f, center.y - boxSpan + backOff - 1.0f),
            ImVec2(center.x + boxSpan - backOff + 1.0f, center.y + boxSpan + backOff - 1.0f),
            color,
            0.0f,
            0,
            1.3f
        );
    }
}

inline void drawWindowClose(ImDrawList* dl, ImVec2 center, float halfSpan, ImU32 color) {
    dl->AddLine(
        ImVec2(center.x - halfSpan, center.y - halfSpan),
        ImVec2(center.x + halfSpan, center.y + halfSpan),
        color,
        1.5f
    );
    dl->AddLine(
        ImVec2(center.x + halfSpan, center.y - halfSpan),
        ImVec2(center.x - halfSpan, center.y + halfSpan),
        color,
        1.5f
    );
}

}  // namespace prism::ui::icons
