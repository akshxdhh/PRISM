#include "rendering/GlyphAtlas.hpp"

#include "utils/Log.hpp"

#include <glad/gl.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(PRISM_HAS_FREETYPE)
#include <ft2build.h>
#include FT_FREETYPE_H
#include <filesystem>
#endif

namespace prism::rendering {

namespace {

void appendUnique(std::vector<std::uint32_t>& dst, std::unordered_set<std::uint32_t>& seen, std::uint32_t cp) {
    if (seen.insert(cp).second) {
        dst.push_back(cp);
    }
}

void appendRange(std::vector<std::uint32_t>& dst, std::unordered_set<std::uint32_t>& seen, std::uint32_t first, std::uint32_t last) {
    for (std::uint32_t cp = first; cp <= last; ++cp) {
        appendUnique(dst, seen, cp);
    }
}

}  // namespace

GlyphAtlas::~GlyphAtlas() {
    destroyGpu();
}

CharacterSetId GlyphAtlas::parseCharacterSetName(std::string_view name) noexcept {
    if (name == "Dense" || name == "Detailed") {
        return CharacterSetId::Dense;
    }
    if (name == "Extended ASCII") {
        return CharacterSetId::ExtendedAscii;
    }
    if (name == "Geometric") {
        return CharacterSetId::Geometric;
    }
    if (name == "Minimal") {
        return CharacterSetId::Minimal;
    }
    return CharacterSetId::Standard;
}

std::vector<std::uint32_t> GlyphAtlas::codepointsForSet(CharacterSetId setId) {
    std::vector<std::uint32_t> out;
    std::unordered_set<std::uint32_t> seen;

    if (setId == CharacterSetId::Minimal) {
        constexpr std::uint32_t kMinimal[] = {' ', '.', ':', '-', '=', '+', '*', '#', '%', '@'};
        for (std::uint32_t cp : kMinimal) {
            appendUnique(out, seen, cp);
        }
        return out;
    }

    if (setId == CharacterSetId::Geometric) {
        constexpr std::uint32_t kGeom[] = {
            0x0020, 0x00B7, 0x2022, 0x25AA, 0x25AB, 0x25A1, 0x25A0,
            0x25B2, 0x25BC, 0x25C4, 0x25BA, 0x25C6, 0x25C7, 0x25CB, 0x25CF,
            0x25D0, 0x25D1, 0x25D2, 0x25D3, 0x2571, 0x2572, 0x2573,
            0x2500, 0x2502, 0x253C, 0x2591, 0x2592, 0x2593, 0x2588,
            0x2580, 0x2584, 0x258C, 0x2590
        };
        for (std::uint32_t cp : kGeom) {
            appendUnique(out, seen, cp);
        }
        return out;
    }

    // Standard ASCII printable characters (32..126)
    appendRange(out, seen, 0x0020, 0x007E);

    if (setId == CharacterSetId::Standard) {
        return out;
    }

    // Extended Latin/ASCII symbols
    constexpr std::uint32_t kExtendedSymbols[] = {
        0x00A1, 0x00A4, 0x00A6, 0x00A7, 0x00A9, 0x00AC, 0x00AE, 0x00B0,
        0x00B1, 0x00B5, 0x00B6, 0x00B7, 0x00BC, 0x00BD, 0x00BE, 0x00BF,
        0x00D7, 0x00F7
    };
    for (std::uint32_t cp : kExtendedSymbols) {
        appendUnique(out, seen, cp);
    }

    // Box drawing + block shades
    constexpr std::uint32_t kBoxAndBlocks[] = {
        0x2500, 0x2502, 0x250C, 0x2510, 0x2514, 0x2518,
        0x251C, 0x2524, 0x252C, 0x2534, 0x253C,
        0x2550, 0x2551, 0x2554, 0x2557, 0x255A, 0x255D,
        0x2591, 0x2592, 0x2593, 0x2588, 0x2580, 0x2584, 0x258C, 0x2590
    };
    for (std::uint32_t cp : kBoxAndBlocks) {
        appendUnique(out, seen, cp);
    }

    if (setId == CharacterSetId::Dense) {
        constexpr std::uint32_t kDenseExtras[] = {
            0x2022, 0x25AA, 0x25AB, 0x25A0, 0x25B2, 0x25BC, 0x25C6, 0x25CF, 0x25CB,
            0x2571, 0x2572, 0x2573
        };
        for (std::uint32_t cp : kDenseExtras) {
            appendUnique(out, seen, cp);
        }
    }

    return out;
}

utils::Result<void> GlyphAtlas::buildCpuAtlas(int cellWidth, int cellHeight) {
    cellWidth_ = std::clamp(cellWidth, 16, 64);
    cellHeight_ = std::clamp(cellHeight, 24, 96);

    // Master superset containing Standard, Extended ASCII, Dense, Geometric, and Minimal
    std::vector<std::uint32_t> masterCodepoints;
    std::unordered_set<std::uint32_t> seen;
    for (CharacterSetId id : {
             CharacterSetId::Standard,
             CharacterSetId::ExtendedAscii,
             CharacterSetId::Dense,
             CharacterSetId::Geometric,
             CharacterSetId::Minimal}) {
        for (std::uint32_t cp : codepointsForSet(id)) {
            appendUnique(masterCodepoints, seen, cp);
        }
    }

    gridCols_ = 16;
    gridRows_ = static_cast<int>((masterCodepoints.size() + static_cast<std::size_t>(gridCols_) - 1) /
                                 static_cast<std::size_t>(gridCols_));
    atlasWidth_ = gridCols_ * cellWidth_;
    atlasHeight_ = gridRows_ * cellHeight_;

    atlasPixels_.assign(static_cast<std::size_t>(atlasWidth_) * static_cast<std::size_t>(atlasHeight_), 0);
    allGlyphs_.clear();
    allGlyphs_.resize(masterCodepoints.size());
    codepointToIndex_.clear();

    bool rasterized = false;

    auto rasterizeBlockElement = [&](std::size_t glyphIndex, std::uint32_t cp) -> bool {
        if (cp != 0x2588 && cp != 0x2593 && cp != 0x2592 && cp != 0x2591 &&
            cp != 0x2580 && cp != 0x2584 && cp != 0x258C && cp != 0x2590) {
            return false;
        }
        const int slotX = static_cast<int>(glyphIndex % static_cast<std::size_t>(gridCols_));
        const int slotY = static_cast<int>(glyphIndex / static_cast<std::size_t>(gridCols_));
        for (int py = 0; py < cellHeight_; ++py) {
            for (int px = 0; px < cellWidth_; ++px) {
                std::uint8_t val = 0;
                if (cp == 0x2588) val = 255;
                else if (cp == 0x2580) val = (py < cellHeight_ / 2) ? 255 : 0;
                else if (cp == 0x2584) val = (py >= cellHeight_ / 2) ? 255 : 0;
                else if (cp == 0x258C) val = (px < cellWidth_ / 2) ? 255 : 0;
                else if (cp == 0x2590) val = (px >= cellWidth_ / 2) ? 255 : 0;
                else if (cp == 0x2593) val = (((px / 2) + (py / 2)) % 2 == 0) ? 220 : 120;
                else if (cp == 0x2592) val = (((px / 2) + (py / 2)) % 2 == 0) ? 180 : 40;
                else if (cp == 0x2591) val = (((px / 2) % 2 == 0) && ((py / 2) % 2 == 0)) ? 170 : 15;

                const std::size_t dstX = static_cast<std::size_t>(slotX * cellWidth_ + px);
                const std::size_t dstY = static_cast<std::size_t>(slotY * cellHeight_ + py);
                atlasPixels_[dstY * static_cast<std::size_t>(atlasWidth_) + dstX] = val;
            }
        }
        computeGlyphMetricsFromBitmap(glyphIndex, slotX, slotY);
        return true;
    };

#ifdef _WIN32
    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    if (memDc != nullptr) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = cellWidth_;
        bmi.bmiHeader.biHeight = -cellHeight_;  // top-down DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* dibBits = nullptr;
        HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
        if (dib != nullptr && dibBits != nullptr) {
            HGDIOBJ oldBmp = SelectObject(memDc, dib);

            const int fontHeight = -static_cast<int>(std::lround(static_cast<double>(cellHeight_) * 0.84));
            HFONT primaryFont = CreateFontW(
                fontHeight, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas"
            );
            HFONT symbolFont = CreateFontW(
                fontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI Symbol"
            );

            if (primaryFont != nullptr) {
                SetBkMode(memDc, OPAQUE);
                SetBkColor(memDc, RGB(0, 0, 0));
                SetTextColor(memDc, RGB(255, 255, 255));
                SetTextAlign(memDc, TA_LEFT | TA_TOP);

                for (std::size_t i = 0; i < masterCodepoints.size(); ++i) {
                    const std::uint32_t cp = masterCodepoints[i];
                    allGlyphs_[i].codepoint = cp;
                    codepointToIndex_[cp] = i;

                    const wchar_t wch = static_cast<wchar_t>(cp);
                    HFONT chosenFont = primaryFont;
                    if (symbolFont != nullptr) {
                        SelectObject(memDc, primaryFont);
                        WORD glyphIdx = 0;
                        if (GetGlyphIndicesW(memDc, &wch, 1, &glyphIdx, GGI_MARK_NONEXISTING_GLYPHS) == 1 &&
                            glyphIdx == 0xFFFF) {
                            chosenFont = symbolFont;
                        }
                    }
                    SelectObject(memDc, chosenFont);

                    // Clear cell DIB to black
                    std::fill_n(
                        static_cast<std::uint32_t*>(dibBits),
                        static_cast<std::size_t>(cellWidth_) * static_cast<std::size_t>(cellHeight_),
                        0u
                    );

                    // Procedural precision rendering for full/partial block elements so there are zero seams
                    if (rasterizeBlockElement(i, cp)) {
                        continue;
                    }

                    SIZE textSize{};
                    GetTextExtentPoint32W(memDc, &wch, 1, &textSize);
                    const int drawX = (cellWidth_ - static_cast<int>(textSize.cx)) / 2;
                    const int drawY = (cellHeight_ - static_cast<int>(textSize.cy)) / 2;
                    RECT clipRect{0, 0, cellWidth_, cellHeight_};
                    ExtTextOutW(memDc, drawX, drawY, ETO_CLIPPED, &clipRect, &wch, 1, nullptr);

                    const int slotX = static_cast<int>(i % static_cast<std::size_t>(gridCols_));
                    const int slotY = static_cast<int>(i / static_cast<std::size_t>(gridCols_));
                    const auto* srcPixels = static_cast<const std::uint8_t*>(dibBits);

                    for (int py = 0; py < cellHeight_; ++py) {
                        for (int px = 0; px < cellWidth_; ++px) {
                            const std::size_t srcIdx =
                                (static_cast<std::size_t>(py) * static_cast<std::size_t>(cellWidth_) +
                                 static_cast<std::size_t>(px)) * 4u;
                            // Max RGB channel from antialiased GDI DIB
                            const std::uint8_t lum = std::max({
                                srcPixels[srcIdx + 0],
                                srcPixels[srcIdx + 1],
                                srcPixels[srcIdx + 2]
                            });
                            const std::size_t dstX = static_cast<std::size_t>(slotX * cellWidth_ + px);
                            const std::size_t dstY = static_cast<std::size_t>(slotY * cellHeight_ + py);
                            atlasPixels_[dstY * static_cast<std::size_t>(atlasWidth_) + dstX] = lum;
                        }
                    }

                    computeGlyphMetricsFromBitmap(i, slotX, slotY);
                }

                rasterized = true;
                DeleteObject(primaryFont);
            }
            if (symbolFont != nullptr) {
                DeleteObject(symbolFont);
            }
            SelectObject(memDc, oldBmp);
            DeleteObject(dib);
        }
        DeleteDC(memDc);
    }
    if (screenDc != nullptr) {
        ReleaseDC(nullptr, screenDc);
    }
#elif defined(PRISM_HAS_FREETYPE)
    FT_Library ftLib = nullptr;
    if (FT_Init_FreeType(&ftLib) == 0 && ftLib != nullptr) {
        static constexpr const char* kFontCandidates[] = {
            "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
            "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
            "/usr/share/fonts/truetype/ubuntu/UbuntuMono-R.ttf",
            "/usr/share/fonts/TTF/DejaVuSansMono.ttf"
        };
        FT_Face face = nullptr;
        for (const char* path : kFontCandidates) {
            if (std::filesystem::exists(path) && FT_New_Face(ftLib, path, 0, &face) == 0) {
                break;
            }
        }
        if (face != nullptr) {
            const int pixelSize = std::max(12, static_cast<int>(std::lround(static_cast<double>(cellHeight_) * 0.78)));
            FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(pixelSize));
            const int baselineY = (cellHeight_ * 3) / 4;

            for (std::size_t i = 0; i < masterCodepoints.size(); ++i) {
                const std::uint32_t cp = masterCodepoints[i];
                allGlyphs_[i].codepoint = cp;
                codepointToIndex_[cp] = i;

                if (rasterizeBlockElement(i, cp)) {
                    continue;
                }

                const int slotX = static_cast<int>(i % static_cast<std::size_t>(gridCols_));
                const int slotY = static_cast<int>(i / static_cast<std::size_t>(gridCols_));
                if (FT_Load_Char(face, cp, FT_LOAD_RENDER) == 0 && face->glyph != nullptr) {
                    const FT_GlyphSlot g = face->glyph;
                    const int bw = static_cast<int>(g->bitmap.width);
                    const int bh = static_cast<int>(g->bitmap.rows);
                    const int drawX = std::max(0, (cellWidth_ - bw) / 2);
                    const int drawY = baselineY - g->bitmap_top;

                    for (int py = 0; py < bh; ++py) {
                        const int cy = drawY + py;
                        if (cy < 0 || cy >= cellHeight_) continue;
                        for (int px = 0; px < bw; ++px) {
                            const int cx = drawX + px;
                            if (cx < 0 || cx >= cellWidth_) continue;
                            const std::uint8_t val = g->bitmap.buffer[static_cast<std::size_t>(py) * g->bitmap.pitch + px];
                            const std::size_t dstX = static_cast<std::size_t>(slotX * cellWidth_ + cx);
                            const std::size_t dstY = static_cast<std::size_t>(slotY * cellHeight_ + cy);
                            atlasPixels_[dstY * static_cast<std::size_t>(atlasWidth_) + dstX] = val;
                        }
                    }
                }
                computeGlyphMetricsFromBitmap(i, slotX, slotY);
            }
            rasterized = true;
            FT_Done_Face(face);
        }
        FT_Done_FreeType(ftLib);
    }
#endif

    if (!rasterized) {
        return utils::Error{
            .code = utils::ErrorCode::GraphicsInitFailed,
            .message = "Failed to rasterize glyph atlas (no supported OS font backend)",
            .context = "GlyphAtlas::buildCpuAtlas"
        };
    }

    buildActiveSetTable(activeSetName_);
    PRISM_LOG_INFO(
        "render",
        "Built glyph atlas ({}x{}, {} glyphs, cell={}x{})",
        atlasWidth_,
        atlasHeight_,
        allGlyphs_.size(),
        cellWidth_,
        cellHeight_
    );
    return utils::Result<void>::ok();
}

void GlyphAtlas::computeGlyphMetricsFromBitmap(std::size_t glyphIndex, int slotX, int slotY) {
    GlyphMetrics& m = allGlyphs_[glyphIndex];
    m.cellWidth = cellWidth_;
    m.cellHeight = cellHeight_;

    const float invW = 1.0f / static_cast<float>(atlasWidth_);
    const float invH = 1.0f / static_cast<float>(atlasHeight_);
    const int x0 = slotX * cellWidth_;
    const int y0 = slotY * cellHeight_;

    // Inset UV by half a texel to prevent atlas bleeding under linear filtering
    m.uvMinX = (static_cast<float>(x0) + 0.5f) * invW;
    m.uvMinY = (static_cast<float>(y0) + 0.5f) * invH;
    m.uvMaxX = (static_cast<float>(x0 + cellWidth_) - 0.5f) * invW;
    m.uvMaxY = (static_cast<float>(y0 + cellHeight_) - 0.5f) * invH;

    double sumLum = 0.0;
    int inkPixels = 0;
    int minInkX = cellWidth_;
    int maxInkX = -1;
    int minInkY = cellHeight_;
    int maxInkY = -1;

    std::array<double, 4> quadSum{0.0, 0.0, 0.0, 0.0};
    std::array<int, 4> quadCount{0, 0, 0, 0};
    std::array<double, 6> zoneSum{};
    std::array<int, 6> zoneCount{};
    std::array<double, 12> bmSum{};
    std::array<int, 12> bmCount{};

    const int halfW = cellWidth_ / 2;
    const int halfH = cellHeight_ / 2;

    for (int py = 0; py < cellHeight_; ++py) {
        const int zRow = std::min(2, (py * 3) / cellHeight_);
        const int bRow = std::min(3, (py * 4) / cellHeight_);
        for (int px = 0; px < cellWidth_; ++px) {
            const std::uint8_t byteVal =
                atlasPixels_[static_cast<std::size_t>(y0 + py) * static_cast<std::size_t>(atlasWidth_) +
                             static_cast<std::size_t>(x0 + px)];
            const double norm = static_cast<double>(byteVal) / 255.0;
            sumLum += norm;
            if (byteVal > 20) {
                ++inkPixels;
                minInkX = std::min(minInkX, px);
                maxInkX = std::max(maxInkX, px);
                minInkY = std::min(minInkY, py);
                maxInkY = std::max(maxInkY, py);
            }

            const int qIdx = (py >= halfH ? 2 : 0) + (px >= halfW ? 1 : 0);
            quadSum[static_cast<std::size_t>(qIdx)] += norm;
            quadCount[static_cast<std::size_t>(qIdx)] += 1;

            const int zCol = (px >= halfW) ? 1 : 0;
            const int zIdx = zRow * 2 + zCol;
            zoneSum[static_cast<std::size_t>(zIdx)] += norm;
            zoneCount[static_cast<std::size_t>(zIdx)] += 1;

            const int bCol = std::min(2, (px * 3) / cellWidth_);
            const int bIdx = bRow * 3 + bCol;
            bmSum[static_cast<std::size_t>(bIdx)] += norm;
            bmCount[static_cast<std::size_t>(bIdx)] += 1;
        }
    }

    const double totalPx = static_cast<double>(cellWidth_ * cellHeight_);
    m.averageLuminance = static_cast<float>(sumLum / totalPx);
    m.inkCoverage = static_cast<float>(static_cast<double>(inkPixels) / totalPx);
    m.inkWidth = (maxInkX >= minInkX) ? (maxInkX - minInkX + 1) : 0;
    m.inkHeight = (maxInkY >= minInkY) ? (maxInkY - minInkY + 1) : 0;

    // Raw perceptual visual density before per-set normalization
    m.visualDensity = 0.65f * m.averageLuminance + 0.35f * m.inkCoverage;

    m.quadTopLeft = quadCount[0] > 0 ? static_cast<float>(quadSum[0] / quadCount[0]) : 0.0f;
    m.quadTopRight = quadCount[1] > 0 ? static_cast<float>(quadSum[1] / quadCount[1]) : 0.0f;
    m.quadBottomLeft = quadCount[2] > 0 ? static_cast<float>(quadSum[2] / quadCount[2]) : 0.0f;
    m.quadBottomRight = quadCount[3] > 0 ? static_cast<float>(quadSum[3] / quadCount[3]) : 0.0f;

    for (std::size_t zi = 0; zi < 6; ++zi) {
        m.zones[zi] = zoneCount[zi] > 0 ? static_cast<float>(zoneSum[zi] / zoneCount[zi]) : 0.0f;
    }

    float bmMin = 1.0f;
    float bmMax = 0.0f;
    double bmMean = 0.0;
    for (std::size_t bi = 0; bi < 12; ++bi) {
        const float v = bmCount[bi] > 0 ? static_cast<float>(bmSum[bi] / bmCount[bi]) : 0.0f;
        m.normBitmap3x4[bi] = v;
        bmMin = std::min(bmMin, v);
        bmMax = std::max(bmMax, v);
        bmMean += static_cast<double>(v);
    }
    bmMean /= 12.0;
    m.localContrast = std::clamp(bmMax - bmMin, 0.0f, 1.0f);

    double bmVar = 0.0;
    for (float v : m.normBitmap3x4) {
        const double dv = static_cast<double>(v) - bmMean;
        bmVar += dv * dv;
    }
    bmVar /= 12.0;

    // 3x3 Sobel directional edge characteristics (H, V, +45 slash '/', -45 backslash '\')
    double sumGx = 0.0;
    double sumGy = 0.0;
    double sumSlash = 0.0;
    double sumBackslash = 0.0;
    auto sampleNorm = [this, x0, y0](int px, int py) -> double {
        const int cx = std::clamp(px, 0, cellWidth_ - 1);
        const int cy = std::clamp(py, 0, cellHeight_ - 1);
        return static_cast<double>(
            atlasPixels_[static_cast<std::size_t>(y0 + cy) * static_cast<std::size_t>(atlasWidth_) +
                         static_cast<std::size_t>(x0 + cx)]
        ) / 255.0;
    };
    for (int py = 1; py < cellHeight_ - 1; ++py) {
        for (int px = 1; px < cellWidth_ - 1; ++px) {
            const double tl = sampleNorm(px - 1, py - 1);
            const double tc = sampleNorm(px,     py - 1);
            const double tr = sampleNorm(px + 1, py - 1);
            const double ml = sampleNorm(px - 1, py);
            const double mr = sampleNorm(px + 1, py);
            const double bl = sampleNorm(px - 1, py + 1);
            const double bc = sampleNorm(px,     py + 1);
            const double br = sampleNorm(px + 1, py + 1);

            const double gx = 0.25 * ((tr + 2.0 * mr + br) - (tl + 2.0 * ml + bl));
            const double gy = 0.25 * ((bl + 2.0 * bc + br) - (tl + 2.0 * tc + tr));
            sumGx += std::abs(gx);
            sumGy += std::abs(gy);
            sumSlash += 0.70710678 * std::abs(gx + gy);
            sumBackslash += 0.70710678 * std::abs(gx - gy);
        }
    }
    const double innerPx = static_cast<double>(std::max(1, (cellWidth_ - 2) * (cellHeight_ - 2)));
    // Vertical strokes produce strong horizontal gradient (gx); horizontal strokes produce strong vertical gradient (gy)
    m.verticalEdgeStrength = static_cast<float>(sumGx / innerPx);
    m.horizontalEdgeStrength = static_cast<float>(sumGy / innerPx);
    m.diagSlashStrength = static_cast<float>(sumSlash / innerPx);
    m.diagBackslashStrength = static_cast<float>(sumBackslash / innerPx);
    m.diagonalBias = (m.quadTopLeft + m.quadBottomRight) - (m.quadTopRight + m.quadBottomLeft);

    m.spatialSpread = std::clamp(static_cast<float>(std::sqrt(bmVar) * 2.6), 0.0f, 1.0f);
    // Relative dispersion (coefficient of variation) measures true spatial balance independent of glyph brightness;
    // balanced/symmetric fills ('*', '#', '%', 'M', 'W', ':') score high uniformity while lopsided ('`', 'L', '7', '_') score low.
    const float relDispersion = (bmMean > 1e-4)
        ? static_cast<float>(std::sqrt(bmVar) / bmMean)
        : 0.0f;
    m.uniformity = (glyphIndex == 0 || m.codepoint == 0x0020)
        ? 1.0f
        : std::clamp(1.0f - 0.48f * relDispersion, 0.0f, 1.0f);
}

void GlyphAtlas::buildActiveSetTable(std::string_view setName) {
    activeSetName_ = std::string(setName);
    const CharacterSetId setId = parseCharacterSetName(setName);
    const auto codepoints = codepointsForSet(setId);

    // 1. Preserve unmodified Legacy v1.0 metrics for authentic side-by-side comparison
    legacyActiveSetGlyphs_.clear();
    legacyActiveSetGlyphs_.reserve(codepoints.size());
    {
        float legMaxDensity = 0.0f;
        float legMaxQuad = 0.0f;
        float legMaxEdge = 0.0f;
        for (std::uint32_t cp : codepoints) {
            const auto it = codepointToIndex_.find(cp);
            if (it == codepointToIndex_.end()) continue;
            const GlyphMetrics& src = allGlyphs_[it->second];
            legMaxDensity = std::max(legMaxDensity, src.visualDensity);
            legMaxQuad = std::max({legMaxQuad, src.quadTopLeft, src.quadTopRight, src.quadBottomLeft, src.quadBottomRight});
            legMaxEdge = std::max({legMaxEdge, src.horizontalEdgeStrength, src.verticalEdgeStrength});
            GlyphMetrics gm = src;
            legacyActiveSetGlyphs_.push_back(gm);
        }
        const float invD = legMaxDensity > 1e-4f ? (1.0f / legMaxDensity) : 1.0f;
        const float invQ = legMaxQuad > 1e-4f ? (1.0f / legMaxQuad) : 1.0f;
        const float invE = legMaxEdge > 1e-4f ? (1.0f / legMaxEdge) : 1.0f;
        for (GlyphMetrics& gm : legacyActiveSetGlyphs_) {
            gm.legacyVisualDensity = (gm.codepoint == 0x0020)
                ? 0.0f
                : std::clamp(gm.visualDensity * invD, 0.01f, 1.0f);
            gm.legacyQuadTL = std::clamp(gm.quadTopLeft * invQ, 0.0f, 1.0f);
            gm.legacyQuadTR = std::clamp(gm.quadTopRight * invQ, 0.0f, 1.0f);
            gm.legacyQuadBL = std::clamp(gm.quadBottomLeft * invQ, 0.0f, 1.0f);
            gm.legacyQuadBR = std::clamp(gm.quadBottomRight * invQ, 0.0f, 1.0f);
            gm.legacyHEdge = std::clamp(gm.horizontalEdgeStrength * invE, 0.0f, 1.0f);
            gm.legacyVEdge = std::clamp(gm.verticalEdgeStrength * invE, 0.0f, 1.0f);
            gm.legacyDiag = std::clamp(gm.diagonalBias * invQ, -1.0f, 1.0f);
            gm.legacySpread = gm.spatialSpread;
            gm.visualDensity = gm.legacyVisualDensity;
        }
        std::sort(legacyActiveSetGlyphs_.begin(), legacyActiveSetGlyphs_.end(), [](const GlyphMetrics& a, const GlyphMetrics& b) {
            if (a.legacyVisualDensity != b.legacyVisualDensity) return a.legacyVisualDensity < b.legacyVisualDensity;
            return a.codepoint < b.codepoint;
        });
    }

    // 2. Build PRISM v1.1 normalized feature table
    activeSetGlyphs_.clear();
    activeSetGlyphs_.reserve(codepoints.size());

    std::vector<float> rawLumSamples;
    std::vector<float> rawInkSamples;
    std::vector<float> edgeSamples;
    float maxSubcell = 0.0f;
    float maxEdge4 = 0.0f;
    float maxRawLum = 0.0f;
    float maxRawInk = 0.0f;

    for (std::uint32_t cp : codepoints) {
        const auto it = codepointToIndex_.find(cp);
        if (it == codepointToIndex_.end()) {
            continue;
        }
        GlyphMetrics gm = allGlyphs_[it->second];
        maxSubcell = std::max({maxSubcell, gm.quadTopLeft, gm.quadTopRight, gm.quadBottomLeft, gm.quadBottomRight});
        for (float z : gm.zones) maxSubcell = std::max(maxSubcell, z);
        for (float bv : gm.normBitmap3x4) maxSubcell = std::max(maxSubcell, bv);

        const float localEdgeMax = std::max({
            gm.horizontalEdgeStrength,
            gm.verticalEdgeStrength,
            gm.diagSlashStrength,
            gm.diagBackslashStrength
        });
        maxEdge4 = std::max(maxEdge4, localEdgeMax);
        maxRawLum = std::max(maxRawLum, gm.averageLuminance);
        maxRawInk = std::max(maxRawInk, gm.inkCoverage);

        if (cp != 0x0020) {
            // Pure physical fill/luminance weighting prevents sparse characters ('L', 'c', '_') from inflating into midtones
            rawLumSamples.push_back(std::max(0.0f, gm.averageLuminance));
            rawInkSamples.push_back(std::max(0.0f, gm.inkCoverage));
            edgeSamples.push_back(localEdgeMax);
        }
        activeSetGlyphs_.push_back(gm);
    }

    auto percentile = [](std::vector<float> vals, double q) -> float {
        if (vals.empty()) return 1.0f;
        std::sort(vals.begin(), vals.end());
        const std::size_t idx = static_cast<std::size_t>(std::clamp(q, 0.0, 1.0) * static_cast<double>(vals.size() - 1));
        return std::max(1e-4f, vals[idx]);
    };

    const float p94Lum = percentile(rawLumSamples, 0.94);
    const float maxPercepLum = !rawLumSamples.empty()
        ? *std::max_element(rawLumSamples.begin(), rawLumSamples.end())
        : 1.0f;
    const float p94Ink = percentile(rawInkSamples, 0.94);
    const float maxPercepInk = !rawInkSamples.empty()
        ? *std::max_element(rawInkSamples.begin(), rawInkSamples.end())
        : 1.0f;
    const float refEdge4 = std::max(1e-4f, percentile(edgeSamples, 0.96));
    const bool typographyOnlySet = (maxRawLum < 0.55f);

    // Smooth piecewise-calibrated normalization: anchors midtones cleanly at physical ink weight (~0.84 at P90)
    // while smoothly spreading the dense highlight tier ('#','8','B','$','0','W','%','N','Q','&','M','g','@') to 1.0.
    auto normalizePerceptual = [typographyOnlySet](float rawVal, float p94, float maxVal) -> float {
        const float p = std::max(0.0f, rawVal);
        if (!typographyOnlySet || maxVal <= p94 * 1.03f) {
            return std::clamp(p / std::max(1e-4f, maxVal), 0.01f, 1.0f);
        }
        constexpr float kShoulderY = 0.84f;
        if (p <= p94) {
            return std::clamp((p / std::max(1e-4f, p94)) * kShoulderY, 0.01f, kShoulderY);
        }
        const float t = (p - p94) / std::max(1e-4f, maxVal - p94);
        return std::clamp(kShoulderY + (1.0f - kShoulderY) * t, kShoulderY, 1.0f);
    };

    const float invSubcell = maxSubcell > 1e-4f ? (1.0f / maxSubcell) : 1.0f;
    const float invEdge = 1.0f / refEdge4;

    for (GlyphMetrics& gm : activeSetGlyphs_) {
        if (gm.codepoint == 0x0020) {
            gm.normLuminance = 0.0f;
            gm.normInkCoverage = 0.0f;
            gm.visualDensity = 0.0f;
        } else {
            gm.normLuminance = normalizePerceptual(gm.averageLuminance, p94Lum, maxPercepLum);
            gm.normInkCoverage = normalizePerceptual(gm.inkCoverage, p94Ink, maxPercepInk);
            gm.visualDensity = std::clamp(0.72f * gm.normLuminance + 0.28f * gm.normInkCoverage, 0.01f, 1.0f);
        }

        gm.quadTopLeft = std::clamp(gm.quadTopLeft * invSubcell, 0.0f, 1.0f);
        gm.quadTopRight = std::clamp(gm.quadTopRight * invSubcell, 0.0f, 1.0f);
        gm.quadBottomLeft = std::clamp(gm.quadBottomLeft * invSubcell, 0.0f, 1.0f);
        gm.quadBottomRight = std::clamp(gm.quadBottomRight * invSubcell, 0.0f, 1.0f);
        for (float& z : gm.zones) {
            z = std::clamp(z * invSubcell, 0.0f, 1.0f);
        }
        for (float& bv : gm.normBitmap3x4) {
            bv = std::clamp(bv * invSubcell, 0.0f, 1.0f);
        }

        gm.horizontalEdgeStrength = std::clamp(gm.horizontalEdgeStrength * invEdge, 0.0f, 1.0f);
        gm.verticalEdgeStrength = std::clamp(gm.verticalEdgeStrength * invEdge, 0.0f, 1.0f);
        gm.diagSlashStrength = std::clamp(gm.diagSlashStrength * invEdge, 0.0f, 1.0f);
        gm.diagBackslashStrength = std::clamp(gm.diagBackslashStrength * invEdge, 0.0f, 1.0f);
        gm.diagonalBias = std::clamp(gm.diagonalBias * invSubcell, -1.0f, 1.0f);
    }

    // Sort by perceptual visualDensity ascending for binary search & early-exit LUT scanning
    std::sort(activeSetGlyphs_.begin(), activeSetGlyphs_.end(), [](const GlyphMetrics& a, const GlyphMetrics& b) {
        if (a.visualDensity != b.visualDensity) {
            return a.visualDensity < b.visualDensity;
        }
        return a.codepoint < b.codepoint;
    });
}

utils::Result<void> GlyphAtlas::uploadToGpu(std::string_view initialCharacterSet) {
    if (!isCpuReady()) {
        if (auto res = buildCpuAtlas(); !res) {
            return res.error();
        }
    }

    if (atlasTextureId_ == 0) {
        glGenTextures(1, &atlasTextureId_);
    }
    glBindTexture(GL_TEXTURE_2D, atlasTextureId_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(
        GL_TEXTURE_2D,
        0,
        GL_R8,
        atlasWidth_,
        atlasHeight_,
        0,
        GL_RED,
        GL_UNSIGNED_BYTE,
        atlasPixels_.data()
    );
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    buildActiveSetTable(initialCharacterSet);
    uploadActiveSetLutToGpu();

    return utils::Result<void>::ok();
}

void GlyphAtlas::selectCharacterSet(std::string_view characterSetName) {
    if (activeSetName_ == characterSetName && lutTextureId_ != 0) {
        return;
    }
    buildActiveSetTable(characterSetName);
    if (atlasTextureId_ != 0) {
        uploadActiveSetLutToGpu();
    }
}

void GlyphAtlas::uploadActiveSetLutToGpu() {
    if (activeSetGlyphs_.empty()) {
        return;
    }

    const int count = static_cast<int>(activeSetGlyphs_.size());
    // 8 rows x count columns RGBA32F LUT texture (PRISM v1.1):
    // Row 0: (uvMinX, uvMinY, uvMaxX, uvMaxY)
    // Row 1: (normVisualDensity, normLuminance, normInkCoverage, rawInkCoverage)
    // Row 2: (zoneTL, zoneTR, zoneML, zoneMR)
    // Row 3: (zoneBL, zoneBR, horizontalEdgeStrength, verticalEdgeStrength)
    // Row 4: (diagSlashStrength, diagBackslashStrength, uniformity, localContrast)
    // Row 5: (bm0, bm1, bm2, bm3)
    // Row 6: (bm4, bm5, bm6, bm7)
    // Row 7: (bm8, bm9, bm10, bm11)
    std::vector<float> lut(static_cast<std::size_t>(count) * 8u * 4u, 0.0f);

    for (int i = 0; i < count; ++i) {
        const auto& gm = activeSetGlyphs_[static_cast<std::size_t>(i)];
        const auto rowOffset = [count, i](int r) -> std::size_t {
            return (static_cast<std::size_t>(r) * static_cast<std::size_t>(count) + static_cast<std::size_t>(i)) * 4u;
        };

        const std::size_t r0 = rowOffset(0);
        lut[r0 + 0] = gm.uvMinX;
        lut[r0 + 1] = gm.uvMinY;
        lut[r0 + 2] = gm.uvMaxX;
        lut[r0 + 3] = gm.uvMaxY;

        const std::size_t r1 = rowOffset(1);
        lut[r1 + 0] = gm.visualDensity;
        lut[r1 + 1] = gm.normLuminance;
        lut[r1 + 2] = gm.normInkCoverage;
        lut[r1 + 3] = gm.inkCoverage;

        const std::size_t r2 = rowOffset(2);
        lut[r2 + 0] = gm.zones[0];
        lut[r2 + 1] = gm.zones[1];
        lut[r2 + 2] = gm.zones[2];
        lut[r2 + 3] = gm.zones[3];

        const std::size_t r3 = rowOffset(3);
        lut[r3 + 0] = gm.zones[4];
        lut[r3 + 1] = gm.zones[5];
        lut[r3 + 2] = gm.horizontalEdgeStrength;
        lut[r3 + 3] = gm.verticalEdgeStrength;

        const std::size_t r4 = rowOffset(4);
        lut[r4 + 0] = gm.diagSlashStrength;
        lut[r4 + 1] = gm.diagBackslashStrength;
        lut[r4 + 2] = gm.uniformity;
        lut[r4 + 3] = gm.localContrast;

        const std::size_t r5 = rowOffset(5);
        lut[r5 + 0] = gm.normBitmap3x4[0];
        lut[r5 + 1] = gm.normBitmap3x4[1];
        lut[r5 + 2] = gm.normBitmap3x4[2];
        lut[r5 + 3] = gm.normBitmap3x4[3];

        const std::size_t r6 = rowOffset(6);
        lut[r6 + 0] = gm.normBitmap3x4[4];
        lut[r6 + 1] = gm.normBitmap3x4[5];
        lut[r6 + 2] = gm.normBitmap3x4[6];
        lut[r6 + 3] = gm.normBitmap3x4[7];

        const std::size_t r7 = rowOffset(7);
        lut[r7 + 0] = gm.normBitmap3x4[8];
        lut[r7 + 1] = gm.normBitmap3x4[9];
        lut[r7 + 2] = gm.normBitmap3x4[10];
        lut[r7 + 3] = gm.normBitmap3x4[11];
    }

    if (lutTextureId_ == 0) {
        glGenTextures(1, &lutTextureId_);
    }
    glBindTexture(GL_TEXTURE_2D, lutTextureId_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, count, 8, 0, GL_RGBA, GL_FLOAT, lut.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    // Also upload 4-row unmodified Legacy v1.0 LUT for side-by-side developer comparison
    if (!legacyActiveSetGlyphs_.empty()) {
        const int legCount = static_cast<int>(legacyActiveSetGlyphs_.size());
        std::vector<float> legLut(static_cast<std::size_t>(legCount) * 4u * 4u, 0.0f);
        for (int i = 0; i < legCount; ++i) {
            const auto& gm = legacyActiveSetGlyphs_[static_cast<std::size_t>(i)];
            const std::size_t r0 = static_cast<std::size_t>(i) * 4u;
            const std::size_t r1 = (static_cast<std::size_t>(legCount) + static_cast<std::size_t>(i)) * 4u;
            const std::size_t r2 = (static_cast<std::size_t>(legCount) * 2u + static_cast<std::size_t>(i)) * 4u;
            const std::size_t r3 = (static_cast<std::size_t>(legCount) * 3u + static_cast<std::size_t>(i)) * 4u;

            legLut[r0 + 0] = gm.uvMinX;
            legLut[r0 + 1] = gm.uvMinY;
            legLut[r0 + 2] = gm.uvMaxX;
            legLut[r0 + 3] = gm.uvMaxY;

            legLut[r1 + 0] = gm.legacyVisualDensity;
            legLut[r1 + 1] = gm.averageLuminance;
            legLut[r1 + 2] = gm.inkCoverage;
            legLut[r1 + 3] = 0.0f;

            legLut[r2 + 0] = gm.legacyQuadTL;
            legLut[r2 + 1] = gm.legacyQuadTR;
            legLut[r2 + 2] = gm.legacyQuadBL;
            legLut[r2 + 3] = gm.legacyQuadBR;

            legLut[r3 + 0] = gm.legacyHEdge;
            legLut[r3 + 1] = gm.legacyVEdge;
            legLut[r3 + 2] = gm.legacyDiag;
            legLut[r3 + 3] = gm.legacySpread;
        }
        if (legacyLutTextureId_ == 0) {
            glGenTextures(1, &legacyLutTextureId_);
        }
        glBindTexture(GL_TEXTURE_2D, legacyLutTextureId_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, legCount, 4, 0, GL_RGBA, GL_FLOAT, legLut.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

void GlyphAtlas::destroyGpu() noexcept {
    if (legacyLutTextureId_ != 0) {
        glDeleteTextures(1, &legacyLutTextureId_);
        legacyLutTextureId_ = 0;
    }
    if (lutTextureId_ != 0) {
        glDeleteTextures(1, &lutTextureId_);
        lutTextureId_ = 0;
    }
    if (atlasTextureId_ != 0) {
        glDeleteTextures(1, &atlasTextureId_);
        atlasTextureId_ = 0;
    }
}

}  // namespace prism::rendering
