#include "ui/MainWindow.hpp"

#include "ui/Icons.hpp"
#include "utils/Log.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <shobjidl.h>
#endif

namespace prism::ui {

namespace {

// NEXUS-inspired Industrial Palette
constexpr ImVec4 kBg        = ImVec4(0.0314f, 0.0353f, 0.0314f, 1.00f); // #080908
constexpr ImVec4 kSurface   = ImVec4(0.0784f, 0.0863f, 0.0745f, 1.00f); // #141613
constexpr ImVec4 kElevated  = ImVec4(0.1137f, 0.1255f, 0.1020f, 1.00f); // #1D201A
constexpr ImVec4 kText      = ImVec4(0.9569f, 0.9569f, 0.9412f, 1.00f); // #F4F4F0
constexpr ImVec4 kTextSec   = ImVec4(0.5725f, 0.5843f, 0.5451f, 1.00f); // #92958B
constexpr ImVec4 kLime      = ImVec4(0.8431f, 1.0000f, 0.0000f, 1.00f); // #D7FF00
constexpr ImVec4 kBorder    = ImVec4(0.1882f, 0.2000f, 0.1608f, 1.00f); // #303329

constexpr ImU32 kColBg      = IM_COL32(8, 9, 8, 255);
constexpr ImU32 kColBorder  = IM_COL32(48, 51, 41, 255);
constexpr ImU32 kColLime    = IM_COL32(215, 255, 0, 255);
constexpr ImU32 kColText    = IM_COL32(244, 244, 240, 255);
constexpr ImU32 kColTextSec = IM_COL32(146, 149, 139, 255);

void setTooltipIfHovered(const char* text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", text);
    }
}

std::string formatTimecode(double seconds) {
    if (seconds < 0.0 || !std::isfinite(seconds)) {
        return "00:00.00";
    }
    const int totalCentis = static_cast<int>(std::floor(seconds * 100.0 + 0.5));
    const int centis = totalCentis % 100;
    const int totalSecs = totalCentis / 100;
    const int secs = totalSecs % 60;
    const int mins = (totalSecs / 60) % 60;
    const int hours = totalSecs / 3600;

    char buf[32]{};
    if (hours > 0) {
        std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%02d", hours, mins, secs, centis);
    } else {
        std::snprintf(buf, sizeof(buf), "%02d:%02d.%02d", mins, secs, centis);
    }
    return std::string(buf);
}

#if defined(__linux__)
std::string runLinuxCommandCapture(const char* cmd) {
    FILE* pipe = popen(cmd, "r");
    if (pipe == nullptr) {
        return {};
    }
    std::string out;
    char buf[512]{};
    while (std::fgets(buf, sizeof(buf), pipe) != nullptr) {
        out.append(buf);
    }
    const int status = pclose(pipe);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
        out.pop_back();
    }
    return (status == 0) ? out : std::string{};
}
#endif

std::string browseForVideoFile() {
#ifdef _WIN32
    wchar_t fileBuf[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter =
        L"Video Files (*.mp4;*.mkv;*.mov;*.avi;*.webm;*.m4v)\0*.mp4;*.mkv;*.mov;*.avi;*.webm;*.m4v\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

    if (GetOpenFileNameW(&ofn) == TRUE) {
        const int needed = WideCharToMultiByte(CP_UTF8, 0, fileBuf, -1, nullptr, 0, nullptr, nullptr);
        if (needed > 1) {
            std::string utf8(static_cast<std::size_t>(needed - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, fileBuf, -1, utf8.data(), needed, nullptr, nullptr);
            return utf8;
        }
    }
#elif defined(__linux__)
    std::string res = runLinuxCommandCapture(
        "zenity --file-selection --title=\"Open Video File\" "
        "--file-filter=\"Video Files | *.mp4 *.mkv *.mov *.avi *.webm *.m4v\" "
        "--file-filter=\"All Files | *\" 2>/dev/null"
    );
    if (!res.empty()) {
        return res;
    }
    res = runLinuxCommandCapture(
        "kdialog --getopenfilename . \"*.mp4 *.mkv *.mov *.avi *.webm *.m4v|Video Files\" 2>/dev/null"
    );
    if (!res.empty()) {
        return res;
    }
#endif
    return {};
}

std::string browseForFolder(const std::string& initialDir) {
#ifdef _WIN32
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool needUninit = SUCCEEDED(coHr);

    std::string result;
    IFileOpenDialog* dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dialog))) && dialog != nullptr) {
        DWORD options = 0;
        if (SUCCEEDED(dialog->GetOptions(&options))) {
            dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
        }

        if (!initialDir.empty()) {
            const int wLen = MultiByteToWideChar(CP_UTF8, 0, initialDir.c_str(), -1, nullptr, 0);
            if (wLen > 1) {
                std::wstring wDir(static_cast<std::size_t>(wLen - 1), L'\0');
                MultiByteToWideChar(CP_UTF8, 0, initialDir.c_str(), -1, wDir.data(), wLen);
                IShellItem* initItem = nullptr;
                if (SUCCEEDED(SHCreateItemFromParsingName(wDir.c_str(), nullptr, IID_PPV_ARGS(&initItem))) && initItem != nullptr) {
                    dialog->SetFolder(initItem);
                    initItem->Release();
                }
            }
        }

        if (SUCCEEDED(dialog->Show(nullptr))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item)) && item != nullptr) {
                PWSTR wPath = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wPath)) && wPath != nullptr) {
                    const int needed = WideCharToMultiByte(CP_UTF8, 0, wPath, -1, nullptr, 0, nullptr, nullptr);
                    if (needed > 1) {
                        result.assign(static_cast<std::size_t>(needed - 1), '\0');
                        WideCharToMultiByte(CP_UTF8, 0, wPath, -1, result.data(), needed, nullptr, nullptr);
                    }
                    CoTaskMemFree(wPath);
                }
                item->Release();
            }
        }
        dialog->Release();
    }

    if (needUninit) {
        CoUninitialize();
    }
    return result;
#elif defined(__linux__)
    (void)initialDir;
    std::string res = runLinuxCommandCapture(
        "zenity --file-selection --directory --title=\"Select Export Directory\" 2>/dev/null"
    );
    if (!res.empty()) {
        return res;
    }
    res = runLinuxCommandCapture(
        "kdialog --getexistingdirectory . 2>/dev/null"
    );
    return res;
#else
    (void)initialDir;
    return {};
#endif
}

// High-contrast Acid Lime CTA (#D7FF00 with #080908 ink, selective primary actions only)
bool drawLimeButton(const char* label, ImVec2 size = ImVec2(0.0f, 0.0f), bool withArrow = false, const UiFonts* fonts = nullptr) {
    ImGui::PushStyleColor(ImGuiCol_Button, kLime);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.910f, 1.000f, 0.250f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.730f, 0.870f, 0.000f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Border, kLime);
    ImGui::PushStyleColor(ImGuiCol_Text, kBg);
    if (fonts != nullptr && fonts->bold != nullptr) {
        ImGui::PushFont(fonts->bold);
    }

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::Button(label, size);
    const ImVec2 btnSize = ImGui::GetItemRectSize();

    if (fonts != nullptr && fonts->bold != nullptr) {
        ImGui::PopFont();
    }
    ImGui::PopStyleColor(5);

    if (withArrow) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float arrowX = pos.x + btnSize.x - 14.0f;
        const float arrowY = pos.y + btnSize.y * 0.5f;
        icons::drawDiagonalArrow(dl, ImVec2(arrowX, arrowY), 7.5f, kColBg);
    }
    return clicked;
}

// Crisp dark button with selective lime dot/hairline indicator when active
bool drawTechSegmentedButton(const char* label, bool active, ImVec2 size = ImVec2(0.0f, 0.0f), bool showLimeDot = true) {
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, kElevated);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.153f, 0.169f, 0.137f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_Border, kLime);
        ImGui::PushStyleColor(ImGuiCol_Text, kText);
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, kSurface);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kElevated);
        ImGui::PushStyleColor(ImGuiCol_Border, kBorder);
        ImGui::PushStyleColor(ImGuiCol_Text, kTextSec);
    }

    const bool clicked = ImGui::Button(label, size);
    if (active && showLimeDot) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 rMin = ImGui::GetItemRectMin();
        const ImVec2 rMax = ImGui::GetItemRectMax();
        dl->AddCircleFilled(ImVec2(rMin.x + 8.0f, (rMin.y + rMax.y) * 0.5f), 2.5f, kColLime, 10);
    }
    ImGui::PopStyleColor(4);
    return clicked;
}

void drawSectionHeading(const char* indexTag, const char* title, const UiFonts* fonts) {
    ImGui::Spacing();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    // Subtle 2x12 lime index marker bar
    dl->AddRectFilled(
        ImVec2(cursor.x, cursor.y + 3.0f),
        ImVec2(cursor.x + 3.0f, cursor.y + 15.0f),
        kColLime
    );

    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 9.0f);
    if (fonts != nullptr && fonts->mono != nullptr) {
        ImGui::PushFont(fonts->mono);
    }
    ImGui::TextColored(kTextSec, "%s", indexTag);
    if (fonts != nullptr && fonts->mono != nullptr) {
        ImGui::PopFont();
    }

    ImGui::SameLine(0.0f, 6.0f);
    if (fonts != nullptr && fonts->section != nullptr) {
        ImGui::PushFont(fonts->section);
    }
    ImGui::TextColored(kText, "%s", title);
    if (fonts != nullptr && fonts->section != nullptr) {
        ImGui::PopFont();
    }
    ImGui::Separator();
}

void drawPropertyRow(const char* label, const char* value, const UiFonts* fonts, bool accentValue = false) {
    ImGui::TextColored(kTextSec, "%s", label);
    ImGui::SameLine(108.0f);
    if (fonts != nullptr && fonts->mono != nullptr) {
        ImGui::PushFont(fonts->mono);
    }
    ImGui::TextColored(accentValue ? kLime : kText, "%s", value);
    if (fonts != nullptr && fonts->mono != nullptr) {
        ImGui::PopFont();
    }
}

void drawCustomTimeline(
    const char* id,
    float* valueSec,
    float minSec,
    float maxSec,
    float width,
    float height,
    bool enabled,
    bool* outChanged,
    bool* outActive
) {
    *outChanged = false;
    *outActive = false;

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(width, height));
    const bool isHovered = ImGui::IsItemHovered();
    const bool isActive = ImGui::IsItemActive();
    *outActive = isActive;

    const float safeSpan = std::max(0.001f, maxSec - minSec);
    if (enabled && isActive) {
        const float mouseX = ImGui::GetIO().MousePos.x;
        const float frac = std::clamp((mouseX - pos.x) / std::max(1.0f, width), 0.0f, 1.0f);
        const float newVal = minSec + frac * safeSpan;
        if (std::abs(newVal - *valueSec) > 1e-4f) {
            *valueSec = newVal;
            *outChanged = true;
        }
    }

    const float norm = enabled
        ? std::clamp((*valueSec - minSec) / safeSpan, 0.0f, 1.0f)
        : 0.0f;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float midY = pos.y + height * 0.5f;
    const float trackHalfH = (isHovered || isActive) ? 2.0f : 1.0f;

    // Inactive hairline rail
    dl->AddRectFilled(
        ImVec2(pos.x, midY - trackHalfH),
        ImVec2(pos.x + width, midY + trackHalfH),
        enabled ? kColBorder : IM_COL32(30, 32, 27, 255)
    );

    if (enabled) {
        const float headX = pos.x + norm * width;
        // Elapsed acid-lime rail
        dl->AddRectFilled(
            ImVec2(pos.x, midY - trackHalfH),
            ImVec2(headX, midY + trackHalfH),
            kColLime
        );

        // Minimal tick marks along rail
        for (int t = 1; t < 10; ++t) {
            const float tx = pos.x + (static_cast<float>(t) / 10.0f) * width;
            dl->AddLine(ImVec2(tx, midY + 4.0f), ImVec2(tx, midY + 7.0f), kColBorder, 1.0f);
        }

        // Sharp vertical acid-lime playhead marker
        const float headHalfH = (isHovered || isActive) ? 9.0f : 7.0f;
        const float headHalfW = (isHovered || isActive) ? 2.5f : 2.0f;
        dl->AddRectFilled(
            ImVec2(headX - headHalfW, midY - headHalfH),
            ImVec2(headX + headHalfW, midY + headHalfH),
            kColLime
        );
    }
}

void renderTechSliderChrome(
    const ImVec2& pos,
    float width,
    float height,
    float norm,
    bool hovered,
    bool active,
    bool disabled,
    const char* label,
    const char* valText,
    const UiFonts* fonts
) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float alpha = ImGui::GetStyle().Alpha;
    auto scaleAlpha = [&](ImU32 col) -> ImU32 {
        const std::uint32_t a = (col >> IM_COL32_A_SHIFT) & 0xFFu;
        const std::uint32_t na = static_cast<std::uint32_t>(std::clamp(static_cast<float>(a) * alpha, 0.0f, 255.0f));
        return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (na << IM_COL32_A_SHIFT);
    };

    const ImU32 bgCol = scaleAlpha((hovered || active) ? IM_COL32(29, 32, 26, 255) : IM_COL32(20, 22, 19, 255));
    const ImU32 borderCol = scaleAlpha(active ? kColLime : (hovered ? IM_COL32(72, 76, 62, 255) : kColBorder));
    dl->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), bgCol, 2.0f);
    dl->AddRect(pos, ImVec2(pos.x + width, pos.y + height), borderCol, 2.0f);

    // Thin bottom progress track + vertical lime marker (zero overlap with text)
    const float barY0 = pos.y + height - 3.0f;
    const float barY1 = pos.y + height;
    const float fillW = std::clamp(norm, 0.0f, 1.0f) * std::max(0.0f, width - 2.0f);
    const ImU32 accentCol = scaleAlpha(disabled ? IM_COL32(95, 100, 86, 255) : kColLime);
    if (fillW > 0.5f) {
        dl->AddRectFilled(ImVec2(pos.x + 1.0f, barY0), ImVec2(pos.x + 1.0f + fillW, barY1), accentCol);
    }
    const float markerX = std::clamp(pos.x + 1.0f + fillW, pos.x + 2.0f, pos.x + width - 3.0f);
    dl->AddRectFilled(
        ImVec2(markerX - 1.5f, pos.y + height - 7.0f),
        ImVec2(markerX + 1.5f, pos.y + height),
        accentCol
    );

    const float textY = pos.y + (height - 3.0f - ImGui::GetFontSize()) * 0.5f;
    dl->AddText(ImVec2(pos.x + 8.0f, textY), scaleAlpha((hovered || active) ? kColText : kColTextSec), label);

    ImFont* valFont = (fonts != nullptr && fonts->mono != nullptr) ? fonts->mono : ImGui::GetFont();
    const float valFontSize = valFont->FontSize;
    const ImVec2 valSz = valFont->CalcTextSizeA(valFontSize, 1.0e6f, 0.0f, valText);
    const float valY = pos.y + (height - 3.0f - valFontSize) * 0.5f;
    dl->AddText(
        valFont,
        valFontSize,
        ImVec2(pos.x + width - 8.0f - valSz.x, valY),
        scaleAlpha(active ? kColLime : kColText),
        valText
    );
}

bool drawTechSliderFloat(
    const char* id,
    const char* label,
    float* value,
    float minVal,
    float maxVal,
    const char* valueFmt,
    float width,
    const UiFonts* fonts
) {
    const float height = 24.0f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool disabled = (ImGui::GetStyle().Alpha < 0.95f);

    bool changed = false;
    const float span = std::max(1e-6f, maxVal - minVal);
    if (!disabled && active) {
        const float frac = std::clamp((ImGui::GetIO().MousePos.x - pos.x) / std::max(1.0f, width), 0.0f, 1.0f);
        const float nextVal = std::clamp(minVal + frac * span, minVal, maxVal);
        if (std::abs(nextVal - *value) > 1e-5f) {
            *value = nextVal;
            changed = true;
        }
    }

    char valBuf[48]{};
    std::snprintf(valBuf, sizeof(valBuf), valueFmt, *value);
    const float norm = std::clamp((*value - minVal) / span, 0.0f, 1.0f);
    renderTechSliderChrome(pos, width, height, norm, hovered, active, disabled, label, valBuf, fonts);
    return changed;
}

bool drawTechSliderInt(
    const char* id,
    const char* label,
    int* value,
    int minVal,
    int maxVal,
    const char* valueFmt,
    float width,
    const UiFonts* fonts
) {
    const float height = 24.0f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool disabled = (ImGui::GetStyle().Alpha < 0.95f);

    bool changed = false;
    const int span = std::max(1, maxVal - minVal);
    if (!disabled && active) {
        const float frac = std::clamp((ImGui::GetIO().MousePos.x - pos.x) / std::max(1.0f, width), 0.0f, 1.0f);
        const int nextVal = std::clamp(minVal + static_cast<int>(std::lround(frac * static_cast<float>(span))), minVal, maxVal);
        if (nextVal != *value) {
            *value = nextVal;
            changed = true;
        }
    }

    char valBuf[48]{};
    std::snprintf(valBuf, sizeof(valBuf), valueFmt, *value);
    const float norm = std::clamp(static_cast<float>(*value - minVal) / static_cast<float>(span), 0.0f, 1.0f);
    renderTechSliderChrome(pos, width, height, norm, hovered, active, disabled, label, valBuf, fonts);
    return changed;
}

}  // namespace

UiFrameOutput MainWindow::render(
    core::AppConfig& config,
    const UiFrameInput& input,
    const UiCallbacks& callbacks
) {
    UiFrameOutput output{};
    handleShortcuts(input, callbacks);

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);

    constexpr ImGuiWindowFlags rootFlags =
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus |
        ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::Begin("##PRISM_Root", nullptr, rootFlags);
    ImGui::PopStyleVar(2);

    const float totalW = vp->Size.x;
    const float totalH = vp->Size.y;

    if (fullscreenPreview_) {
        output.requestedViewportWidth = std::max(64, static_cast<int>(totalW));
        output.requestedViewportHeight = std::max(64, static_cast<int>(totalH));

        if (input.viewportTextureId != 0) {
            ImGui::Image(
                static_cast<ImTextureID>(static_cast<std::uintptr_t>(input.viewportTextureId)),
                ImVec2(totalW, totalH),
                ImVec2(0.0f, 1.0f),
                ImVec2(1.0f, 0.0f)
            );
        }
        renderFullscreenOverlay(config, input, callbacks);
        ImGui::End();
        return output;
    }

    const float topBarH = 52.0f;
    const float bottomBarH = 56.0f;
    const float middleH = std::max(180.0f, totalH - topBarH - bottomBarH);
    const bool allowRightPanel = showRightPanel_ && (totalW >= 780.0f);
    const float rightPanelW = allowRightPanel ? std::clamp(totalW * 0.24f, 290.0f, 352.0f) : 0.0f;
    const float centerW = std::max(320.0f, totalW - rightPanelW);

    renderTopBar(config, input, callbacks, totalW, topBarH, output);

    // Asymmetric Workspace: Dominant Black Preview Canvas + Sleek Compact Settings Rail
    ImGui::SetCursorPos(ImVec2(0.0f, topBarH));
    renderCentralArea(config, input, callbacks, centerW, middleH, output);

    if (allowRightPanel) {
        ImGui::SetCursorPos(ImVec2(centerW, topBarH));
        renderRightSettingsPanel(config, input, callbacks, rightPanelW, middleH);
    }

    ImGui::SetCursorPos(ImVec2(0.0f, topBarH + middleH));
    renderBottomPlaybackBar(input, callbacks, totalW, bottomBarH);

    if (openSettingsModal_) {
        ImGui::OpenPopup("Settings##PRISM");
        openSettingsModal_ = false;
    }
    renderSettingsModal(config, input, callbacks);

    if (openExportModal_) {
        ImGui::OpenPopup("Export##PRISM");
        openExportModal_ = false;
        exportLocalError_.clear();
    }
    renderExportModal(config, input, callbacks);

    if (showDiagnosticsWindow_) {
        renderDiagnosticsWindow(config, input);
    }
    output.diagnosticsActive = showDiagnosticsWindow_;

    ImGui::End();
    return output;
}

void MainWindow::handleShortcuts(const UiFrameInput& input, const UiCallbacks& callbacks) {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) {
        return;
    }

    if (ImGui::IsKeyPressed(ImGuiKey_F9)) {
        showDiagnosticsWindow_ = !showDiagnosticsWindow_;
    }

    if (ImGui::IsKeyPressed(ImGuiKey_F11)) {
        fullscreenPreview_ = !fullscreenPreview_;
        if (callbacks.onFullscreenPreviewChanged) {
            callbacks.onFullscreenPreviewChanged(fullscreenPreview_);
        }
    }
    if (fullscreenPreview_ && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        fullscreenPreview_ = false;
        if (callbacks.onFullscreenPreviewChanged) {
            callbacks.onFullscreenPreviewChanged(false);
        }
    }

    if (input.mediaInfo.loaded && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) {
        if (ImGui::IsKeyPressed(ImGuiKey_Space) && callbacks.onPlayPauseToggle) {
            callbacks.onPlayPauseToggle();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && callbacks.onStepBackward) {
            callbacks.onStepBackward();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && callbacks.onStepForward) {
            callbacks.onStepForward();
        }
    }
}

void MainWindow::renderTopBar(
    const core::AppConfig& config,
    const UiFrameInput& input,
    const UiCallbacks& callbacks,
    float width,
    float height,
    UiFrameOutput& out
) {
    (void)config;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kBg);
    ImGui::BeginChild("##TopBar", ImVec2(width, height), false, ImGuiWindowFlags_NoScrollbar);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();

    // Crisp hairline bottom rule
    dl->AddLine(
        ImVec2(origin.x, origin.y + height - 1.0f),
        ImVec2(origin.x + width, origin.y + height - 1.0f),
        kColBorder,
        1.0f
    );

    // PRISM Mark + Condensed Editorial Wordmark
    const ImVec2 logoCenter(origin.x + 26.0f, origin.y + height * 0.5f);
    icons::drawPrismLogo(dl, logoCenter, 10.5f);

    ImGui::SetCursorPos(ImVec2(46.0f, (height - 24.0f) * 0.5f - 1.0f));
    if (input.fonts != nullptr && input.fonts->title != nullptr) {
        ImGui::PushFont(input.fonts->title);
    }
    ImGui::TextColored(kText, "PRISM");
    if (input.fonts != nullptr && input.fonts->title != nullptr) {
        ImGui::PopFont();
    }

    // Right action cluster: IMPORT | EXPORT | PANEL | SETTINGS | [MIN | MAX | CLOSE]
    const float btnH = 30.0f;
    const float topPad = (height - btnH) * 0.5f;
    const float importW = 118.0f;
    const float exportW = 80.0f;
    const float panelW = 76.0f;
    const float settingsW = 32.0f;
    const float winBtnW = 30.0f;
    const float closeBtnW = 34.0f;
    const float gap = 8.0f;
    const float winGap = 4.0f;
    const float rightClusterW =
        importW + exportW + panelW + settingsW + gap * 3.0f +
        14.0f +  // vertical rule + spacing before window controls
        winBtnW * 2.0f + closeBtnW + winGap * 2.0f + 14.0f;
    const float rightClusterX = std::max(180.0f, width - rightClusterW);

    // Small lime status indicator dot + Project name (truncated safely before right cluster)
    const float projZoneEnd = rightClusterX - 18.0f;
    if (projZoneEnd >= 240.0f) {
        const ImVec2 sepPos(origin.x + 114.0f, origin.y + 15.0f);
        dl->AddLine(sepPos, ImVec2(sepPos.x, origin.y + height - 15.0f), kColBorder, 1.0f);

        const ImVec2 dotCenter(origin.x + 130.0f, origin.y + height * 0.5f);
        const bool isLive = (input.playbackState == core::PlaybackState::Playing) || input.exportProgress.active;
        dl->AddCircleFilled(
            dotCenter,
            3.0f,
            (input.mediaInfo.loaded || isLive) ? kColLime : IM_COL32(105, 110, 98, 255),
            10
        );

        if (input.fonts != nullptr && input.fonts->mono != nullptr) {
            ImGui::PushFont(input.fonts->mono);
        }
        const float textY = (height - ImGui::GetTextLineHeight()) * 0.5f;
        const float maxProjTextW = std::max(80.0f, projZoneEnd - 141.0f);
        ImGui::SetCursorPos(ImVec2(141.0f, textY));
        if (input.mediaInfo.loaded) {
            const std::filesystem::path p(input.mediaInfo.filePath);
            std::string fileLabel = p.filename().string();
            const char* stateTag = input.exportProgress.active
                ? "EXPORTING"
                : (input.playbackState == core::PlaybackState::Playing ? "PLAYING" : "LOADED");
            std::string fullPrefix = "PROJECT // " + fileLabel;
            const std::string tagStr = std::string("[") + stateTag + "]";
            const float tagW = ImGui::CalcTextSize(tagStr.c_str()).x + 12.0f;
            while (fullPrefix.size() > 14 && ImGui::CalcTextSize(fullPrefix.c_str()).x + tagW > maxProjTextW) {
                fileLabel.resize(std::max<std::size_t>(1, fileLabel.size() - 4));
                fullPrefix = "PROJECT // " + fileLabel + "...";
            }
            ImGui::TextColored(kText, "%s", fullPrefix.c_str());
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::SetCursorPosY(textY);
            ImGui::TextColored(isLive ? kLime : kTextSec, "%s", tagStr.c_str());
            setTooltipIfHovered(input.mediaInfo.filePath.c_str());
        } else {
            if (maxProjTextW >= 180.0f) {
                ImGui::TextColored(kTextSec, "PROJECT // NO SOURCE LOADED");
            } else {
                ImGui::TextColored(kTextSec, "NO SOURCE");
            }
        }
        if (input.fonts != nullptr && input.fonts->mono != nullptr) {
            ImGui::PopFont();
        }
    }

    ImGui::SetCursorPos(ImVec2(rightClusterX, topPad));

    if (drawLimeButton("IMPORT   ", ImVec2(importW, btnH), true, input.fonts)) {
        const std::string chosen = browseForVideoFile();
        if (!chosen.empty() && callbacks.onOpenVideo) {
            callbacks.onOpenVideo(chosen);
        }
    }
    setTooltipIfHovered("Import a local video file (.mp4, .mkv, .mov, .avi, .webm)");

    ImGui::SameLine(0.0f, gap);
    ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 0.32f);
    ImGui::BeginDisabled(!input.mediaInfo.loaded);
    if (drawTechSegmentedButton("EXPORT", input.mediaInfo.loaded || input.exportProgress.active, ImVec2(exportW, btnH), false)) {
        openExportModal_ = true;
    }
    ImGui::EndDisabled();
    ImGui::PopStyleVar();
    setTooltipIfHovered(
        input.mediaInfo.loaded
            ? "Export ASCII art as MP4, WebM, GIF, PNG, or PNG sequence"
            : "Import a video before exporting"
    );

    ImGui::SameLine(0.0f, gap);
    if (drawTechSegmentedButton("  PANEL", showRightPanel_, ImVec2(panelW, btnH), true)) {
        showRightPanel_ = !showRightPanel_;
    }
    setTooltipIfHovered("Show or hide compact right settings panel");

    ImGui::SameLine(0.0f, gap);
    const ImVec2 gearBtnPos = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##SettingsBtn", ImVec2(settingsW, btnH))) {
        openSettingsModal_ = true;
    }
    icons::drawGear(
        dl,
        ImVec2(gearBtnPos.x + settingsW * 0.5f, gearBtnPos.y + btnH * 0.5f),
        7.0f,
        kColText
    );
    setTooltipIfHovered("Application preferences, system diagnostics, and licenses");

    // Hairline divider before custom borderless window controls
    ImGui::SameLine(0.0f, 7.0f);
    const float divX = ImGui::GetCursorScreenPos().x;
    dl->AddLine(
        ImVec2(divX, origin.y + 14.0f),
        ImVec2(divX, origin.y + height - 14.0f),
        kColBorder,
        1.0f
    );
    ImGui::Dummy(ImVec2(7.0f, btnH));

    // Minimize
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, kSurface);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kElevated);
    ImGui::PushStyleColor(ImGuiCol_Border, kBorder);
    const ImVec2 minPos = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##WinMinimize", ImVec2(winBtnW, btnH))) {
        if (callbacks.onMinimizeWindow) {
            callbacks.onMinimizeWindow();
        }
    }
    icons::drawWindowMinimize(
        dl,
        ImVec2(minPos.x + winBtnW * 0.5f, minPos.y + btnH * 0.5f),
        4.5f,
        ImGui::IsItemHovered() ? kColLime : kColTextSec
    );
    setTooltipIfHovered("Minimize");

    // Maximize / Restore
    ImGui::SameLine(0.0f, winGap);
    const ImVec2 maxPos = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##WinMaximize", ImVec2(winBtnW, btnH))) {
        if (callbacks.onToggleMaximizeWindow) {
            callbacks.onToggleMaximizeWindow();
        }
    }
    icons::drawWindowMaximize(
        dl,
        ImVec2(maxPos.x + winBtnW * 0.5f, maxPos.y + btnH * 0.5f),
        4.5f,
        ImGui::IsItemHovered() ? kColLime : kColTextSec,
        input.isWindowMaximized
    );
    setTooltipIfHovered(input.isWindowMaximized ? "Restore" : "Maximize");
    ImGui::PopStyleColor(3);

    // Close
    ImGui::SameLine(0.0f, winGap);
    ImGui::PushStyleColor(ImGuiCol_Button, kSurface);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.75f, 0.19f, 0.16f, 0.92f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.58f, 0.14f, 0.12f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_Border, kBorder);
    const ImVec2 closePos = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##WinClose", ImVec2(closeBtnW, btnH))) {
        if (callbacks.onExitRequested) {
            callbacks.onExitRequested();
        }
    }
    icons::drawWindowClose(
        dl,
        ImVec2(closePos.x + closeBtnW * 0.5f, closePos.y + btnH * 0.5f),
        4.5f,
        ImGui::IsItemHovered() ? kColText : kColTextSec
    );
    setTooltipIfHovered("Close PRISM");
    ImGui::PopStyleColor(4);

    // Custom borderless header dragging & double-click maximize/restore on empty top bar background
    const bool inTopBar = ImGui::IsMouseHoveringRect(origin, ImVec2(origin.x + width, origin.y + height), false);
    const bool popupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
    if (popupOpen || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            headerDragArmed_ = false;
        }
    }
    if (inTopBar && !popupOpen && !ImGui::IsAnyItemHovered() && !ImGui::IsAnyItemActive()) {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            headerDragArmed_ = false;
            if (callbacks.onToggleMaximizeWindow) {
                callbacks.onToggleMaximizeWindow();
            }
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            headerDragArmed_ = true;
        }
    }
    if (headerDragArmed_ && !popupOpen && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
        headerDragArmed_ = false;
        out.beginWindowDragRequested = true;
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void MainWindow::renderCentralArea(
    core::AppConfig& config,
    const UiFrameInput& input,
    const UiCallbacks& callbacks,
    float width,
    float height,
    UiFrameOutput& out
) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kBg);
    ImGui::BeginChild("##CentralArea", ImVec2(width, height), false, ImGuiWindowFlags_NoScrollbar);

    const float toolbarH = 38.0f;
    const float errorBannerH = input.lastErrorMessage.empty() ? 0.0f : 30.0f;
    const float canvasH = std::max(120.0f, height - toolbarH - errorBannerH);

    // Minimal Preview Toolbar Strip
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kSurface);
    ImGui::BeginChild("##PreviewToolbar", ImVec2(width, toolbarH), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetWindowPos();
        dl->AddLine(ImVec2(p.x, p.y + toolbarH - 1.0f), ImVec2(p.x + width, p.y + toolbarH - 1.0f), kColBorder, 1.0f);

        const float btnH = 24.0f;
        const float padY = (toolbarH - btnH) * 0.5f;

        ImGui::SetCursorPos(ImVec2(14.0f, padY));
        if (drawTechSegmentedButton("  ORIGINAL", !config.renderer.showAsciiPreview, ImVec2(94.0f, btnH), true)) {
            config.renderer.showAsciiPreview = false;
        }
        setTooltipIfHovered("Preview the original decoded video frame");

        ImGui::SameLine(0.0f, 6.0f);
        if (drawTechSegmentedButton("  ASCII", config.renderer.showAsciiPreview, ImVec2(82.0f, btnH), true)) {
            config.renderer.showAsciiPreview = true;
        }
        setTooltipIfHovered("Preview the live GPU-accelerated coloured ASCII reconstruction");

        if (input.mediaInfo.loaded && width >= 600.0f) {
            ImGui::SameLine(0.0f, 16.0f);
            ImGui::SetCursorPosY((toolbarH - ImGui::GetTextLineHeight()) * 0.5f);
            if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                ImGui::PushFont(input.fonts->mono);
            }
            if (config.renderer.showAsciiPreview && input.stats.asciiColumns > 0) {
                ImGui::TextColored(
                    kTextSec,
                    "%dx%d  //  %.2f FPS  //  %dx%d CELLS",
                    input.mediaInfo.width,
                    input.mediaInfo.height,
                    input.mediaInfo.fps,
                    input.stats.asciiColumns,
                    input.stats.asciiRows
                );
            } else {
                ImGui::TextColored(
                    kTextSec,
                    "%dx%d  //  %.2f FPS",
                    input.mediaInfo.width,
                    input.mediaInfo.height,
                    input.mediaInfo.fps
                );
            }
            if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                ImGui::PopFont();
            }
        }

        const float fitW = 92.0f;
        const float fullW = 96.0f;
        const float closeW = input.mediaInfo.loaded ? 68.0f : 0.0f;
        const float closeGap = input.mediaInfo.loaded ? 6.0f : 0.0f;
        const float rightStart = std::max(210.0f, width - (fitW + fullW + closeW + closeGap + 18.0f));

        ImGui::SetCursorPos(ImVec2(rightStart, padY));
        if (drawTechSegmentedButton(config.renderer.fitToWindow ? "  FIT: WIN" : "  FIT: 1:1", config.renderer.fitToWindow, ImVec2(fitW, btnH), true)) {
            config.renderer.fitToWindow = !config.renderer.fitToWindow;
        }
        setTooltipIfHovered("Toggle between aspect-ratio Fit to Window and 1:1 native pixel scale");

        ImGui::SameLine(0.0f, 6.0f);
        if (drawTechSegmentedButton("FULLSCREEN", fullscreenPreview_, ImVec2(fullW, btnH), false)) {
            fullscreenPreview_ = true;
            if (callbacks.onFullscreenPreviewChanged) {
                callbacks.onFullscreenPreviewChanged(true);
            }
        }
        setTooltipIfHovered("Expand preview to fullscreen (F11 or Esc to exit)");

        if (input.mediaInfo.loaded) {
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button("CLOSE", ImVec2(closeW, btnH)) && callbacks.onCloseVideo) {
                callbacks.onCloseVideo();
            }
            setTooltipIfHovered("Unload current video source");
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // Main Preview Canvas
    ImGui::SetCursorPos(ImVec2(0.0f, toolbarH));
    out.requestedViewportWidth = std::max(64, static_cast<int>(width));
    out.requestedViewportHeight = std::max(64, static_cast<int>(canvasH));

    const ImVec2 canvasScreenPos = ImGui::GetCursorScreenPos();
    if (input.viewportTextureId != 0) {
        ImGui::Image(
            static_cast<ImTextureID>(static_cast<std::uintptr_t>(input.viewportTextureId)),
            ImVec2(width, canvasH),
            ImVec2(0.0f, 1.0f),
            ImVec2(1.0f, 0.0f)
        );
    }

    // Subtle registration marks around preview canvas perimeter
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 pMin(canvasScreenPos.x + 14.0f, canvasScreenPos.y + 14.0f);
        const ImVec2 pMax(canvasScreenPos.x + width - 14.0f, canvasScreenPos.y + canvasH - 14.0f);
        icons::drawCrosshair(dl, pMin, 5.0f, IM_COL32(72, 76, 62, 180), 1.0f);
        icons::drawCrosshair(dl, ImVec2(pMax.x, pMin.y), 5.0f, IM_COL32(72, 76, 62, 180), 1.0f);
        icons::drawCrosshair(dl, ImVec2(pMin.x, pMax.y), 5.0f, IM_COL32(72, 76, 62, 180), 1.0f);
        icons::drawCrosshair(dl, pMax, 5.0f, IM_COL32(72, 76, 62, 180), 1.0f);
    }

    if (input.playbackState == core::PlaybackState::Opening) {
        const float cardW = std::min(360.0f, width - 48.0f);
        const float cardH = 92.0f;
        const ImVec2 cardMin(
            canvasScreenPos.x + (width - cardW) * 0.5f,
            canvasScreenPos.y + (canvasH - cardH) * 0.5f
        );
        const ImVec2 cardMax(cardMin.x + cardW, cardMin.y + cardH);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(cardMin, cardMax, IM_COL32(14, 16, 13, 240));
        dl->AddRect(cardMin, cardMax, kColBorder, 0.0f, 0, 1.0f);
        icons::drawCornerBrackets(dl, cardMin, cardMax, 12.0f, kColLime, 1.5f);

        const char* msg = "DECODING MEDIA STREAM...";
        const ImVec2 msgSize = ImGui::CalcTextSize(msg);
        ImGui::SetCursorScreenPos(ImVec2(
            (cardMin.x + cardMax.x - msgSize.x) * 0.5f,
            (cardMin.y + cardMax.y - msgSize.y) * 0.5f
        ));
        ImGui::TextColored(kLime, "%s", msg);
    } else if (!input.mediaInfo.loaded) {
        // NEXUS-inspired Asymmetric Industrial Empty State
        const float containerW = std::min(740.0f, width - 64.0f);
        const float containerH = std::min(340.0f, canvasH - 64.0f);
        const ImVec2 boxMin(
            canvasScreenPos.x + (width - containerW) * 0.5f,
            canvasScreenPos.y + (canvasH - containerH) * 0.5f
        );
        const ImVec2 boxMax(boxMin.x + containerW, boxMin.y + containerH);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(boxMin, boxMax, IM_COL32(12, 14, 11, 224));
        dl->AddRect(boxMin, boxMax, kColBorder, 0.0f, 0, 1.0f);

        // Minimal technical wireframe accents
        icons::drawCornerBrackets(dl, boxMin, boxMax, 14.0f, IM_COL32(146, 149, 139, 160), 1.2f);
        const float splitX = boxMin.x + containerW * 0.56f;
        const float footerY = boxMax.y - 38.0f;
        dl->AddLine(ImVec2(boxMin.x, footerY), ImVec2(boxMax.x, footerY), kColBorder, 1.0f);

        // Left Editorial Typography Block
        const float leftPad = 30.0f;
        const float heroTop = boxMin.y + 26.0f;

        dl->AddCircleFilled(ImVec2(boxMin.x + leftPad + 4.0f, heroTop + 6.0f), 3.2f, kColLime, 10);
        ImGui::SetCursorScreenPos(ImVec2(boxMin.x + leftPad + 14.0f, heroTop - 1.0f));
        if (input.fonts != nullptr && input.fonts->mono != nullptr) {
            ImGui::PushFont(input.fonts->mono);
        }
        ImGui::TextColored(kTextSec, "LOCAL GPU ENGINE // OPENGL 4.6");
        if (input.fonts != nullptr && input.fonts->mono != nullptr) {
            ImGui::PopFont();
        }

        ImGui::SetCursorScreenPos(ImVec2(boxMin.x + leftPad, heroTop + 22.0f));
        if (input.fonts != nullptr && input.fonts->hero != nullptr) {
            ImGui::PushFont(input.fonts->hero);
        }
        ImGui::TextColored(kText, "SIGNAL");
        ImGui::SetCursorScreenPos(ImVec2(boxMin.x + leftPad, heroTop + 74.0f));
        ImGui::TextColored(kText, "TO ASCII.");
        if (input.fonts != nullptr && input.fonts->hero != nullptr) {
            ImGui::PopFont();
        }

        // Sharp acid-lime accent rule under display title
        dl->AddRectFilled(
            ImVec2(boxMin.x + leftPad, heroTop + 138.0f),
            ImVec2(boxMin.x + leftPad + 68.0f, heroTop + 141.0f),
            kColLime
        );

        ImGui::SetCursorScreenPos(ImVec2(boxMin.x + leftPad, heroTop + 150.0f));
        ImGui::PushTextWrapPos(splitX - 24.0f);
        ImGui::TextColored(
            kTextSec,
            "Real-time GPU character synthesis, edge-aware glyph matching, and local offline export."
        );
        ImGui::PopTextWrapPos();

        const bool hasLastVideo =
            !config.video.lastOpenedPath.empty() &&
            std::filesystem::exists(std::filesystem::path(config.video.lastOpenedPath));

        ImGui::SetCursorScreenPos(ImVec2(boxMin.x + leftPad, footerY - 48.0f));
        if (drawLimeButton("IMPORT VIDEO   ", ImVec2(168.0f, 34.0f), true, input.fonts)) {
            const std::string chosen = browseForVideoFile();
            if (!chosen.empty() && callbacks.onOpenVideo) {
                callbacks.onOpenVideo(chosen);
            }
        }
        setTooltipIfHovered("Browse for a local video file or drag and drop directly onto PRISM");

        if (hasLastVideo) {
            ImGui::SetCursorScreenPos(ImVec2(boxMin.x + leftPad + 178.0f, footerY - 48.0f));
            if (drawTechSegmentedButton("REOPEN LAST", false, ImVec2(118.0f, 34.0f), false) && callbacks.onOpenVideo) {
                callbacks.onOpenVideo(config.video.lastOpenedPath);
            }
            const std::string lastName = std::filesystem::path(config.video.lastOpenedPath).filename().string();
            const std::string tip = "Reopen " + lastName;
            setTooltipIfHovered(tip.c_str());
        }

        // Right Acid-Lime Drag-and-Drop Target Zone
        const ImVec2 dropMin(splitX + 12.0f, boxMin.y + 24.0f);
        const ImVec2 dropMax(boxMax.x - 24.0f, footerY - 18.0f);
        dl->AddRectFilled(dropMin, dropMax, IM_COL32(20, 22, 19, 235));
        dl->AddRect(dropMin, dropMax, kColBorder, 0.0f, 0, 1.0f);
        icons::drawCornerBrackets(dl, dropMin, dropMax, 16.0f, kColLime, 2.0f);

        const ImVec2 dropCenter((dropMin.x + dropMax.x) * 0.5f, (dropMin.y + dropMax.y) * 0.5f - 18.0f);
        icons::drawTechGlobe(dl, dropCenter, 34.0f, IM_COL32(48, 51, 41, 220));
        icons::drawUploadBox(dl, dropCenter, 16.0f, kColLime);

        const char* dropHeading = "DROP MEDIA HERE";
        if (input.fonts != nullptr && input.fonts->section != nullptr) {
            ImGui::PushFont(input.fonts->section);
        }
        const ImVec2 dhSize = ImGui::CalcTextSize(dropHeading);
        ImGui::SetCursorScreenPos(ImVec2(dropCenter.x - dhSize.x * 0.5f, dropCenter.y + 42.0f));
        ImGui::TextColored(kText, "%s", dropHeading);
        if (input.fonts != nullptr && input.fonts->section != nullptr) {
            ImGui::PopFont();
        }

        const char* fmtText = "MP4  /  MOV  /  MKV  /  WEBM";
        if (input.fonts != nullptr && input.fonts->mono != nullptr) {
            ImGui::PushFont(input.fonts->mono);
        }
        const ImVec2 fmtSize = ImGui::CalcTextSize(fmtText);
        ImGui::SetCursorScreenPos(ImVec2(dropCenter.x - fmtSize.x * 0.5f, dropCenter.y + 68.0f));
        ImGui::TextColored(kTextSec, "%s", fmtText);
        if (input.fonts != nullptr && input.fonts->mono != nullptr) {
            ImGui::PopFont();
        }

        // Bottom Micro-Telemetry Ticker Strip
        const std::array<const char*, 4> specs = {
            "01 // ZERO CLOUD",
            "02 // GPU INSTANCED",
            "03 // SOBEL EDGE MATCH",
            "04 // 100% OFFLINE"
        };
        const float specStep = containerW / static_cast<float>(specs.size());
        if (input.fonts != nullptr && input.fonts->mono != nullptr) {
            ImGui::PushFont(input.fonts->mono);
        }
        for (std::size_t i = 0; i < specs.size(); ++i) {
            const float sx = boxMin.x + specStep * static_cast<float>(i) + 18.0f;
            if (i > 0) {
                icons::drawCrosshair(dl, ImVec2(boxMin.x + specStep * static_cast<float>(i), footerY + 19.0f), 4.0f, kColLime, 1.0f);
            }
            ImGui::SetCursorScreenPos(ImVec2(sx, footerY + 12.0f));
            ImGui::TextColored(kTextSec, "%s", specs[i]);
        }
        if (input.fonts != nullptr && input.fonts->mono != nullptr) {
            ImGui::PopFont();
        }
    }

    if (!input.lastErrorMessage.empty()) {
        ImGui::SetCursorPos(ImVec2(0.0f, toolbarH + canvasH));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.18f, 0.05f, 0.05f, 0.96f));
        ImGui::BeginChild("##ErrorBanner", ImVec2(width, errorBannerH), false, ImGuiWindowFlags_NoScrollbar);
        ImGui::SetCursorPos(ImVec2(14.0f, 6.0f));
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f), "ERROR // %s", input.lastErrorMessage.c_str());
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void MainWindow::renderRightSettingsPanel(
    core::AppConfig& config,
    const UiFrameInput& input,
    const UiCallbacks& callbacks,
    float width,
    float height
) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kSurface);
    ImGui::BeginChild("##RightSettingsPanel", ImVec2(width, height), false);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(p.x, p.y), ImVec2(p.x, p.y + height), kColBorder, 1.0f);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 7.0f));
    ImGui::BeginChild("##SettingsScroll", ImVec2(width - 2.0f, height), false);
    ImGui::Indent(4.0f);
    const float controlWidth = std::max(120.0f, width - 34.0f);

    // 01 // VIDEO
    drawSectionHeading("01 //", "VIDEO", input.fonts);
    if (input.mediaInfo.loaded) {
        const std::filesystem::path filePath(input.mediaInfo.filePath);
        const std::string fileName = filePath.filename().string();
        drawPropertyRow("SOURCE", fileName.c_str(), input.fonts);
        setTooltipIfHovered(input.mediaInfo.filePath.c_str());

        char resBuf[64]{};
        std::snprintf(resBuf, sizeof(resBuf), "%d x %d", input.mediaInfo.width, input.mediaInfo.height);
        drawPropertyRow("RES", resBuf, input.fonts);

        const std::string durStr = formatTimecode(input.mediaInfo.durationSeconds);
        drawPropertyRow("DURATION", durStr.c_str(), input.fonts);

        char fpsBuf[48]{};
        std::snprintf(
            fpsBuf,
            sizeof(fpsBuf),
            "%.2f FPS%s",
            input.mediaInfo.fps,
            input.mediaInfo.isVariableFrameRate ? " (VFR)" : ""
        );
        drawPropertyRow("RATE", fpsBuf, input.fonts);

        char codecBuf[64]{};
        std::snprintf(
            codecBuf,
            sizeof(codecBuf),
            "%s (%s)",
            input.mediaInfo.codecName.c_str(),
            input.mediaInfo.pixelFormatName.c_str()
        );
        drawPropertyRow("CODEC", codecBuf, input.fonts);
        if (!input.mediaInfo.codecLongName.empty()) {
            const std::string tip = input.mediaInfo.codecLongName + " [" + input.mediaInfo.containerFormat + "]";
            setTooltipIfHovered(tip.c_str());
        }
    } else {
        drawPropertyRow("SOURCE", "-- NO INPUT --", input.fonts);
        drawPropertyRow("RES", "--", input.fonts);
        drawPropertyRow("DURATION", "--:--.--", input.fonts);
        drawPropertyRow("RATE", "--", input.fonts);
        drawPropertyRow("CODEC", "--", input.fonts);
    }

    // 02 // PREVIEW QUALITY
    drawSectionHeading("02 //", "PREVIEW QUALITY", input.fonts);
    static constexpr std::array<const char*, 4> kQualityPresets = {
        "Performance", "Balanced", "Quality", "Ultra"
    };
    int qualityIdx = 1;
    for (int i = 0; i < static_cast<int>(kQualityPresets.size()); ++i) {
        if (config.renderer.previewQuality == kQualityPresets[i]) {
            qualityIdx = i;
            break;
        }
    }
    ImGui::SetNextItemWidth(controlWidth);
    if (ImGui::Combo("##PreviewQuality", &qualityIdx, kQualityPresets.data(), static_cast<int>(kQualityPresets.size()))) {
        config.renderer.previewQuality = kQualityPresets[qualityIdx];
    }
    setTooltipIfHovered(
        "Controls live preview resolution and glyph search fidelity (Performance / Balanced / Quality / Ultra).\n"
        "Export always renders at full Ultra fidelity independently of Preview Quality."
    );

    ImGui::Checkbox("Adaptive Preview Resolution", &config.renderer.adaptivePreviewResolution);
    setTooltipIfHovered("Automatically scales preview render resolution under heavy load to sustain smooth FPS");

    // 03 // ASCII MATRIX
    drawSectionHeading("03 //", "ASCII SETTINGS", input.fonts);

    drawTechSliderInt("##AsciiDensity", "Density", &config.ascii.density, 10, 100, "%d%%", controlWidth, input.fonts);
    setTooltipIfHovered("Controls ASCII grid resolution (more characters = sharper detail)");

    {
        struct DensityPreset { const char* label; int val; };
        static constexpr std::array<DensityPreset, 4> kDensityPresets = {{
            {"  LOW", 35}, {"  MED", 60}, {"  HIGH", 80}, {"  FINE", 95}
        }};
        const float btnW = (controlWidth - 12.0f) * 0.25f;
        for (std::size_t i = 0; i < kDensityPresets.size(); ++i) {
            if (i > 0) ImGui::SameLine(0.0f, 4.0f);
            if (drawTechSegmentedButton(kDensityPresets[i].label, config.ascii.density == kDensityPresets[i].val, ImVec2(btnW, 22.0f), true)) {
                config.ascii.density = kDensityPresets[i].val;
            }
        }
        setTooltipIfHovered("Density presets: Low (35%), Medium (60%), High (80%), Fine (95%)");
    }

    static constexpr std::array<const char*, 5> kCharSets = {
        "Standard", "Dense", "Extended ASCII", "Geometric", "Minimal"
    };
    int charSetIdx = 0;
    for (int i = 0; i < static_cast<int>(kCharSets.size()); ++i) {
        if (config.ascii.characterSet == kCharSets[i]) {
            charSetIdx = i;
            break;
        }
    }
    ImGui::SetNextItemWidth(controlWidth);
    if (ImGui::Combo("##CharSet", &charSetIdx, kCharSets.data(), static_cast<int>(kCharSets.size()))) {
        config.ascii.characterSet = kCharSets[charSetIdx];
    }
    setTooltipIfHovered("Selects the glyph atlas character collection used for reconstruction");

    drawTechSliderFloat("##CharScale", "Character Scale", &config.ascii.characterScale, 0.5f, 2.5f, "%.2fx", controlWidth, input.fonts);
    setTooltipIfHovered("Scales character cell size relative to the video");

    drawTechSliderFloat("##CharSpacing", "Spacing", &config.ascii.characterSpacing, 0.8f, 1.6f, "%.2fx", controlWidth, input.fonts);
    setTooltipIfHovered("Adjusts spacing between rendered characters");

    static constexpr std::array<const char*, 4> kColourModes = {
        "Full RGB", "256-Color", "Monochrome", "Grayscale"
    };
    int colourIdx = 0;
    for (int i = 0; i < static_cast<int>(kColourModes.size()); ++i) {
        if (config.ascii.colourMode == kColourModes[i]) {
            colourIdx = i;
            break;
        }
    }
    ImGui::SetNextItemWidth(controlWidth);
    if (ImGui::Combo("##ColourMode", &colourIdx, kColourModes.data(), static_cast<int>(kColourModes.size()))) {
        config.ascii.colourMode = kColourModes[colourIdx];
    }
    setTooltipIfHovered("Controls per-glyph colour reproduction mode");

    // 04 // IMAGE ADJUSTMENTS
    drawSectionHeading("04 //", "IMAGE ADJUSTMENTS", input.fonts);
    bool adjChanged = false;

    adjChanged |= drawTechSliderFloat("##Detail", "Detail", &config.effects.detailEnhancement, 0.0f, 1.0f, "%.2f", controlWidth, input.fonts);
    setTooltipIfHovered("Sharpening, local contrast enhancement, and texture-aware character detail");

    adjChanged |= drawTechSliderFloat("##EdgeSensitivity", "Edges", &config.ascii.edgeSensitivity, 0.0f, 2.0f, "%.2f", controlWidth, input.fonts);
    setTooltipIfHovered("Sobel edge detection and directional glyph orientation sensitivity");

    adjChanged |= drawTechSliderFloat("##Contrast", "Contrast", &config.effects.contrast, 0.2f, 2.5f, "%.2f", controlWidth, input.fonts);
    setTooltipIfHovered("Expand or compress tonal contrast while preserving highlights and shadows");

    adjChanged |= drawTechSliderFloat("##Gamma", "Gamma", &config.effects.gamma, 0.3f, 2.5f, "%.2f", controlWidth, input.fonts);
    setTooltipIfHovered("Adjust midtone gamma response curve");

    adjChanged |= drawTechSliderFloat("##Saturation", "Saturation", &config.effects.saturation, 0.0f, 2.5f, "%.2f", controlWidth, input.fonts);
    setTooltipIfHovered("Adjust Rec.709 colour intensity (0.00 = grayscale)");

    adjChanged |= drawTechSliderFloat("##Brightness", "Brightness", &config.effects.brightness, -1.0f, 1.0f, "%+.2f", controlWidth, input.fonts);
    setTooltipIfHovered("Adjust overall luminance offset (-1.00 to +1.00)");

    if (drawTechSegmentedButton("RESET ADJUSTMENTS", false, ImVec2(controlWidth, 26.0f), false)) {
        config.effects.brightness = 0.0f;
        config.effects.contrast = 1.0f;
        config.effects.gamma = 1.0f;
        config.effects.saturation = 1.0f;
        config.effects.detailEnhancement = 0.35f;
        config.ascii.edgeSensitivity = 1.0f;
        adjChanged = true;
    }
    setTooltipIfHovered("Reset image quality and colour grading sliders to defaults");

    // 05 // EFFECTS
    drawSectionHeading("05 //", "EFFECTS", input.fonts);
    bool fxChanged = adjChanged;

    fxChanged |= ImGui::Checkbox("Enable Effects", &config.effects.enabled);
    setTooltipIfHovered("Master toggle for all GPU post-processing effects");

    ImGui::BeginDisabled(!config.effects.enabled);
    fxChanged |= drawTechSliderFloat("##EffectIntensity", "Master Mix", &config.effects.effectIntensity, 0.0f, 1.0f, "%.2f", controlWidth, input.fonts);
    setTooltipIfHovered("Master intensity multiplier across all active GPU effects");

    auto renderEffectRow = [&](const char* label, core::EffectChannelConfig& ch, const char* tooltip) {
        ImGui::PushID(label);
        fxChanged |= ImGui::Checkbox("##Enabled", &ch.enabled);
        setTooltipIfHovered(tooltip);
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 0.42f);
        ImGui::BeginDisabled(!ch.enabled);
        const float sliderW = std::max(80.0f, controlWidth - 32.0f);
        fxChanged |= drawTechSliderFloat("##Intensity", label, &ch.intensity, 0.0f, 1.0f, "%.2f", sliderW, input.fonts);
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
        setTooltipIfHovered(tooltip);
        ImGui::PopID();
    };

    renderEffectRow("Bloom", config.effects.bloom, "Bright glyph highlight bloom");
    renderEffectRow("Glow", config.effects.glow, "Soft ambient coloured glyph radiance");
    renderEffectRow("Scanlines", config.effects.scanlines, "Subtle horizontal display scanlines");
    renderEffectRow("Chromatic Aberration", config.effects.chromaticAberration, "Radial RGB channel dispersion");
    renderEffectRow("Film Grain", config.effects.filmGrain, "Animated organic film grain");
    renderEffectRow("Glitch", config.effects.glitch, "Digital slice jitter and RGB split");
    renderEffectRow("Wave Distortion", config.effects.waveDistortion, "Smooth animated sinusoidal wave warp");
    renderEffectRow("Colour Gradients", config.effects.colourGradients, "Animated prism colour gradient overlay");
    ImGui::EndDisabled();

    if (fxChanged) {
        core::ConfigManager::validateAndClamp(config);
        if (callbacks.onEffectsChanged) {
            callbacks.onEffectsChanged();
        }
    }

    // 06 // TELEMETRY
    drawSectionHeading("06 //", "PERFORMANCE", input.fonts);
    {
        char fpsStr[48]{};
        std::snprintf(fpsStr, sizeof(fpsStr), "%.1f FPS", input.stats.fps);
        drawPropertyRow("PREVIEW", fpsStr, input.fonts, input.stats.fps >= 30.0);

        char frameMsStr[64]{};
        std::snprintf(frameMsStr, sizeof(frameMsStr), "%.2f ms (GPU %.2f)", input.stats.frameTimeMs, input.stats.renderTimeMs);
        drawPropertyRow("FRAME", frameMsStr, input.fonts);

        char decMsStr[48]{};
        std::snprintf(decMsStr, sizeof(decMsStr), "%.2f ms", input.stats.decodeTimeMs);
        drawPropertyRow("DECODE", decMsStr, input.fonts);

        char dropStr[32]{};
        std::snprintf(dropStr, sizeof(dropStr), "%llu", static_cast<unsigned long long>(input.stats.droppedFrames));
        drawPropertyRow("DROPPED", dropStr, input.fonts);

        char rResStr[64]{};
        const int pct = static_cast<int>(std::lround(input.stats.renderScale * 100.0f));
        std::snprintf(rResStr, sizeof(rResStr), "%dx%d (%d%%)", input.stats.renderWidth, input.stats.renderHeight, pct);
        drawPropertyRow("RENDER", rResStr, input.fonts);

        std::string gpuShort = input.stats.gpu.renderer;
        if (gpuShort.size() > 20) {
            const auto slashPos = gpuShort.find('/');
            if (slashPos != std::string::npos) {
                gpuShort = gpuShort.substr(0, slashPos);
            }
            if (gpuShort.size() > 22) {
                gpuShort = gpuShort.substr(0, 19) + "...";
            }
        }
        char backendStr[80]{};
        std::snprintf(backendStr, sizeof(backendStr), "%s (GL %d.%d)", gpuShort.c_str(), input.stats.gpu.glMajor, input.stats.gpu.glMinor);
        drawPropertyRow("BACKEND", backendStr, input.fonts);
        if (!input.stats.gpu.renderer.empty()) {
            std::string gpuTip = input.stats.gpu.renderer + "\nOpenGL " + input.stats.gpu.glVersion;
            if (input.stats.gpu.vramTotalMB > 0) {
                gpuTip += "\nVRAM: " + std::to_string(input.stats.gpu.vramAvailableMB) + " / " +
                          std::to_string(input.stats.gpu.vramTotalMB) + " MB free";
            }
            setTooltipIfHovered(gpuTip.c_str());
        }
    }

    ImGui::Spacing();
    ImGui::Unindent(4.0f);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void MainWindow::renderBottomPlaybackBar(
    const UiFrameInput& input,
    const UiCallbacks& callbacks,
    float width,
    float height
) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kBg);
    ImGui::BeginChild("##PlaybackBar", ImVec2(width, height), false, ImGuiWindowFlags_NoScrollbar);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();
    dl->AddLine(origin, ImVec2(origin.x + width, origin.y), kColBorder, 1.0f);

    const bool hasMedia = input.mediaInfo.loaded;
    const float btnH = 28.0f;
    const float stepW = 30.0f;
    const float playW = 36.0f;
    const float topPad = (height - btnH) * 0.5f;
    const float leftMargin = 14.0f;
    const float timeWidth = 176.0f;

    ImGui::BeginDisabled(!hasMedia);

    // Step Backward
    ImGui::SetCursorPos(ImVec2(leftMargin, topPad));
    const ImVec2 stepBackPos = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##StepBack", ImVec2(stepW, btnH)) && callbacks.onStepBackward) {
        callbacks.onStepBackward();
    }
    icons::drawStepBackward(
        dl,
        ImVec2(stepBackPos.x + stepW * 0.5f, stepBackPos.y + btnH * 0.5f),
        11.0f,
        hasMedia ? kColText : kColTextSec
    );
    setTooltipIfHovered("Step backward 1 frame (Left Arrow)");

    // Play / Pause (Acid Lime primary transport control when media loaded)
    ImGui::SameLine(0.0f, 6.0f);
    const ImVec2 playPos = ImGui::GetCursorScreenPos();
    const bool isPlaying = (input.playbackState == core::PlaybackState::Playing);
    if (hasMedia) {
        if (drawLimeButton("##PlayPause", ImVec2(playW, btnH), false, nullptr) && callbacks.onPlayPauseToggle) {
            callbacks.onPlayPauseToggle();
        }
    } else {
        if (ImGui::Button("##PlayPause", ImVec2(playW, btnH)) && callbacks.onPlayPauseToggle) {
            callbacks.onPlayPauseToggle();
        }
    }
    if (isPlaying) {
        icons::drawPause(
            dl,
            ImVec2(playPos.x + playW * 0.5f, playPos.y + btnH * 0.5f),
            12.0f,
            hasMedia ? kColBg : kColTextSec
        );
    } else {
        icons::drawPlay(
            dl,
            ImVec2(playPos.x + playW * 0.5f, playPos.y + btnH * 0.5f),
            12.0f,
            hasMedia ? kColBg : kColTextSec
        );
    }
    setTooltipIfHovered("Play / Pause playback (Space)");

    // Step Forward
    ImGui::SameLine(0.0f, 6.0f);
    const ImVec2 stepFwdPos = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##StepFwd", ImVec2(stepW, btnH)) && callbacks.onStepForward) {
        callbacks.onStepForward();
    }
    icons::drawStepForward(
        dl,
        ImVec2(stepFwdPos.x + stepW * 0.5f, stepFwdPos.y + btnH * 0.5f),
        11.0f,
        hasMedia ? kColText : kColTextSec
    );
    setTooltipIfHovered("Step forward 1 frame (Right Arrow)");

    // Minimal Thin Timeline with Acid-Lime Playhead
    const float transportEnd = leftMargin + stepW + 6.0f + playW + 6.0f + stepW + 20.0f;
    const float timelineW = std::max(100.0f, width - transportEnd - timeWidth - 22.0f);
    const float duration = static_cast<float>(std::max(0.0, input.mediaInfo.durationSeconds));

    if (!isScrubbing_) {
        scrubTimeSec_ = static_cast<float>(std::clamp(input.stats.currentPtsSeconds, 0.0, static_cast<double>(duration)));
    }

    ImGui::SetCursorPos(ImVec2(transportEnd, (height - 22.0f) * 0.5f));
    bool tlChanged = false;
    bool tlActive = false;
    drawCustomTimeline(
        "##Timeline",
        &scrubTimeSec_,
        0.0f,
        std::max(0.01f, duration),
        timelineW,
        22.0f,
        hasMedia,
        &tlChanged,
        &tlActive
    );
    if (tlChanged) {
        isScrubbing_ = true;
        if (callbacks.onSeekSeconds) {
            callbacks.onSeekSeconds(static_cast<double>(scrubTimeSec_));
        }
    }
    if (isScrubbing_ && !tlActive) {
        isScrubbing_ = false;
    }
    setTooltipIfHovered("Drag or click timeline to scrub to any timestamp");

    ImGui::EndDisabled();

    // Crisp Monospace Timecode Readout
    const std::string currentStr = hasMedia ? formatTimecode(input.stats.currentPtsSeconds) : "00:00.00";
    const std::string totalStr = hasMedia ? formatTimecode(input.mediaInfo.durationSeconds) : "00:00.00";

    ImGui::SetCursorPos(ImVec2(width - timeWidth - 10.0f, (height - ImGui::GetTextLineHeight()) * 0.5f));
    if (input.fonts != nullptr && input.fonts->mono != nullptr) {
        ImGui::PushFont(input.fonts->mono);
    }
    ImGui::TextColored(hasMedia ? kText : kTextSec, "%s", currentStr.c_str());
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::TextColored(kTextSec, "/ %s", totalStr.c_str());
    if (input.fonts != nullptr && input.fonts->mono != nullptr) {
        ImGui::PopFont();
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void MainWindow::renderFullscreenOverlay(
    core::AppConfig& config,
    const UiFrameInput& input,
    const UiCallbacks& callbacks
) {
    (void)input;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float pillW = 326.0f;
    const float pillH = 38.0f;
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x - pillW - 18.0f, vp->Pos.y + 18.0f));
    ImGui::SetNextWindowSize(ImVec2(pillW, pillH));

    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.047f, 0.052f, 0.045f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 2.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(7.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    constexpr ImGuiWindowFlags overlayFlags =
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoScrollbar;

    if (ImGui::Begin("##FullscreenControls", nullptr, overlayFlags)) {
        if (drawTechSegmentedButton("  ORIGINAL", !config.renderer.showAsciiPreview, ImVec2(82.0f, 24.0f), true)) {
            config.renderer.showAsciiPreview = false;
        }
        ImGui::SameLine(0.0f, 4.0f);
        if (drawTechSegmentedButton("  ASCII", config.renderer.showAsciiPreview, ImVec2(72.0f, 24.0f), true)) {
            config.renderer.showAsciiPreview = true;
        }
        ImGui::SameLine(0.0f, 4.0f);
        if (drawTechSegmentedButton(config.renderer.fitToWindow ? "  FIT" : "  1:1", config.renderer.fitToWindow, ImVec2(54.0f, 24.0f), true)) {
            config.renderer.fitToWindow = !config.renderer.fitToWindow;
        }
        ImGui::SameLine(0.0f, 6.0f);
        if (drawLimeButton("EXIT (ESC)", ImVec2(90.0f, 24.0f), false, input.fonts)) {
            fullscreenPreview_ = false;
            if (callbacks.onFullscreenPreviewChanged) {
                callbacks.onFullscreenPreviewChanged(false);
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
}

void MainWindow::renderSettingsModal(
    core::AppConfig& config,
    const UiFrameInput& input,
    const UiCallbacks& callbacks
) {
    ImGui::SetNextWindowSize(ImVec2(640.0f, 470.0f), ImGuiCond_Appearing);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f),
        ImGuiCond_Appearing,
        ImVec2(0.5f, 0.5f)
    );

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 3.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 8.0f));

    if (ImGui::BeginPopupModal("Settings##PRISM", nullptr, ImGuiWindowFlags_NoResize)) {
        if (ImGui::BeginTabBar("##SettingsTabs")) {
            if (ImGui::BeginTabItem("PREFERENCES")) {
                ImGui::Spacing();
                if (ImGui::Checkbox("Enable VSync", &config.window.vsync) && callbacks.onVsyncChanged) {
                    callbacks.onVsyncChanged(config.window.vsync);
                }
                setTooltipIfHovered("Synchronize swap buffers with monitor refresh rate");

                ImGui::Checkbox("Loop Video Playback", &config.video.loopPlayback);
                float speed = static_cast<float>(config.video.playbackSpeed);
                if (drawTechSliderFloat("##PlaybackSpeed", "Playback Speed", &speed, 0.25f, 2.0f, "%.2fx", 320.0f, input.fonts)) {
                    config.video.playbackSpeed = static_cast<double>(speed);
                }

                ImGui::Separator();
                ImGui::Checkbox("Show Idle Calibration Grid", &config.renderer.showCalibrationGrid);
                ImGui::ColorEdit3("Canvas Background", config.renderer.clearColor.data());

                ImGui::Separator();
                if (drawLimeButton("SAVE CONFIG", ImVec2(124.0f, 30.0f), false, input.fonts) && callbacks.onSaveConfig) {
                    callbacks.onSaveConfig();
                }
                ImGui::SameLine();
                if (ImGui::Button("RELOAD CONFIG", ImVec2(124.0f, 30.0f)) && callbacks.onReloadConfig) {
                    callbacks.onReloadConfig();
                }
                ImGui::SameLine();
                if (ImGui::Button("RESET DEFAULTS", ImVec2(128.0f, 30.0f)) && callbacks.onResetConfig) {
                    callbacks.onResetConfig();
                }
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("SYSTEM & LOGS")) {
                ImGui::Spacing();
                if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                    ImGui::PushFont(input.fonts->mono);
                }
                ImGui::Text(
                    "FPS: %.1f  |  FRAME: %.2f ms  |  RENDER: %.2f ms  |  DECODE: %.2f ms",
                    input.stats.fps,
                    input.stats.frameTimeMs,
                    input.stats.renderTimeMs,
                    input.stats.decodeTimeMs
                );
                ImGui::Text(
                    "RES: %dx%d (%d%%)  |  DROPPED: %llu  |  QUEUE: %zu/%zu",
                    input.stats.renderWidth,
                    input.stats.renderHeight,
                    static_cast<int>(std::lround(input.stats.renderScale * 100.0f)),
                    static_cast<unsigned long long>(input.stats.droppedFrames),
                    input.stats.bufferedFrames,
                    input.stats.queueCapacity
                );
                ImGui::Text(
                    "GPU: %s  |  GL %s  |  MAXTEX: %dpx",
                    input.stats.gpu.renderer.c_str(),
                    input.stats.gpu.glVersion.c_str(),
                    input.stats.gpu.maxTextureSize
                );
                if (input.stats.gpu.vramTotalMB > 0) {
                    ImGui::Text(
                        "VRAM: %d / %d MB FREE  |  PROCESS RAM: %zu MB",
                        input.stats.gpu.vramAvailableMB,
                        input.stats.gpu.vramTotalMB,
                        input.stats.processWorkingSetMB
                    );
                } else {
                    ImGui::Text("PROCESS RAM: %zu MB", input.stats.processWorkingSetMB);
                }
                ImGui::Text("FFMPEG: %s", input.stats.ffmpegVersion.c_str());
                if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                    ImGui::PopFont();
                }

                ImGui::Separator();
                const char* levels[] = {"ALL", "DEBUG+", "INFO+", "WARN+", "ERROR"};
                ImGui::SetNextItemWidth(120.0f);
                ImGui::Combo("Log Filter", &logLevelFilter_, levels, IM_ARRAYSIZE(levels));
                ImGui::SameLine();
                if (ImGui::Button("CLEAR LOGS")) {
                    utils::Logger::instance().clearEntries();
                }
                ImGui::SameLine();
                if (drawTechSegmentedButton("  DEVELOPER DIAGNOSTICS (F9)", showDiagnosticsWindow_)) {
                    showDiagnosticsWindow_ = !showDiagnosticsWindow_;
                }
                setTooltipIfHovered("Toggle live glyph distribution, tonal histogram, A/B renderer toggle, and visualization maps");

                ImGui::BeginChild("##ModalLogs", ImVec2(0.0f, 165.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
                if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                    ImGui::PushFont(input.fonts->mono);
                }
                const auto entries = utils::Logger::instance().entries();
                for (const auto& entry : entries) {
                    if (static_cast<int>(entry.level) < logLevelFilter_) {
                        continue;
                    }
                    ImVec4 color = kText;
                    if (entry.level == utils::LogLevel::Warn) {
                        color = kLime;
                    } else if (entry.level == utils::LogLevel::Error) {
                        color = ImVec4(1.0f, 0.42f, 0.36f, 1.0f);
                    }
                    ImGui::TextColored(
                        color,
                        "[%s] [%s] [%s] %s",
                        entry.timestamp.c_str(),
                        utils::logLevelToString(entry.level).data(),
                        entry.category.c_str(),
                        entry.message.c_str()
                    );
                }
                if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                    ImGui::PopFont();
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("ABOUT & LICENSES")) {
                ImGui::Spacing();
                if (input.fonts != nullptr && input.fonts->section != nullptr) {
                    ImGui::PushFont(input.fonts->section);
                }
                ImGui::TextColored(kText, "PRISM v1.1 - LOCAL VIDEO TO ASCII ART STUDIO");
                if (input.fonts != nullptr && input.fonts->section != nullptr) {
                    ImGui::PopFont();
                }
                ImGui::TextColored(kTextSec, "Runs 100%% offline on Windows using OpenGL 4.6 Core & FFmpeg.");
                ImGui::Separator();
                ImGui::BeginChild("##LicenseText", ImVec2(0.0f, 260.0f), true);
                ImGui::TextWrapped(
                    "FFmpeg Notice (GNU GPL v3):\n"
                    "This release dynamically links FFmpeg (%s) compiled with --enable-gpl --enable-version3 "
                    "(including libx264, libx265, libvpx, libopus). In accordance with GNU General Public License v3, "
                    "the full license text and third-party notices are included in LICENSE and "
                    "THIRD_PARTY_LICENSES.txt inside the installation directory.\n\n"
                    "Third-Party Libraries & Fonts:\n"
                    "- FFmpeg (libavformat, libavcodec, libavutil, libswscale, libswresample) - GPLv3 / LGPL\n"
                    "- GLFW 3.4 - zlib/libpng License\n"
                    "- GLAD 2 - MIT / Apache 2.0\n"
                    "- Dear ImGui v1.91.8 - MIT License\n"
                    "- nlohmann/json v3.11.3 - MIT License\n"
                    "- Bebas Neue, Inter & Oswald Fonts - SIL Open Font License 1.1",
                    input.stats.ffmpegVersion.c_str()
                );
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 106.0f);
        if (ImGui::Button("CLOSE", ImVec2(90.0f, 30.0f))) {
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(4);
}

void MainWindow::renderExportModal(
    core::AppConfig& config,
    const UiFrameInput& input,
    const UiCallbacks& callbacks
) {
    const std::string sourcePath = input.mediaInfo.filePath;
    if (!exportDialogInitialized_ || (!sourcePath.empty() && exportInitializedForFile_ != sourcePath)) {
        exportDialogInitialized_ = true;
        exportInitializedForFile_ = sourcePath;
        exportResPresetIdx_ = 0;
        exportWidth_ = std::clamp(input.mediaInfo.width > 0 ? input.mediaInfo.width : 1280, 64, 3840);
        exportHeight_ = std::clamp(input.mediaInfo.height > 0 ? input.mediaInfo.height : 720, 64, 2160);
        exportFps_ = static_cast<float>(std::clamp(input.mediaInfo.fps > 1.0 ? input.mediaInfo.fps : 30.0, 1.0, 120.0));
        exportBitrateKbps_ = 8000;
        exportQuality_ = 85;
        exportStartSec_ = 0.0f;
        exportEndSec_ = static_cast<float>(std::max(0.0, input.mediaInfo.durationSeconds));
        exportIncludeAudio_ = input.mediaInfo.hasAudio;

        namespace fs = std::filesystem;
        std::string defaultDir = "exports";
        std::string defaultName = "prism_ascii";
        if (!sourcePath.empty()) {
            const fs::path srcP(sourcePath);
            if (srcP.has_parent_path()) {
                defaultDir = srcP.parent_path().string();
            }
            if (srcP.has_stem()) {
                defaultName = srcP.stem().string() + "_ascii";
            }
        }
        std::snprintf(exportDirBuf_, sizeof(exportDirBuf_), "%s", defaultDir.c_str());
        std::snprintf(exportNameBuf_, sizeof(exportNameBuf_), "%s", defaultName.c_str());
    }

    const ImVec2 viewportCenter = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(viewportCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(590.0f, 640.0f), ImGuiCond_Appearing);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 16.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f, 8.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 5.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 3.0f);

    if (ImGui::BeginPopupModal("Export##PRISM", nullptr, ImGuiWindowFlags_NoResize)) {
        const auto& exp = input.exportProgress;
        const bool isExporting = exp.active;
        const auto selectedFmt = static_cast<export_io::ExportFormat>(std::clamp(exportFormatIdx_, 0, 4));
        const bool isSingleImage = (selectedFmt == export_io::ExportFormat::PNG);
        const bool supportsBitrate =
            (selectedFmt == export_io::ExportFormat::MP4 || selectedFmt == export_io::ExportFormat::WebM);
        const bool supportsAudio =
            (selectedFmt == export_io::ExportFormat::MP4 || selectedFmt == export_io::ExportFormat::WebM) &&
            input.mediaInfo.hasAudio;

        if (input.fonts != nullptr && input.fonts->title != nullptr) {
            ImGui::PushFont(input.fonts->title);
        }
        ImGui::TextColored(kText, "EXPORT ASCII OUTPUT");
        if (input.fonts != nullptr && input.fonts->title != nullptr) {
            ImGui::PopFont();
        }
        ImGui::TextColored(kTextSec, "Offline GPU rendering using active v1.1 ASCII matrix & effects settings.");
        ImGui::Separator();

        ImGui::BeginDisabled(isExporting || !input.mediaInfo.loaded);

        const char* formatLabels[] = {
            export_io::exportFormatLabel(export_io::ExportFormat::MP4),
            export_io::exportFormatLabel(export_io::ExportFormat::WebM),
            export_io::exportFormatLabel(export_io::ExportFormat::GIF),
            export_io::exportFormatLabel(export_io::ExportFormat::PNG),
            export_io::exportFormatLabel(export_io::ExportFormat::PngSequence)
        };
        ImGui::SetNextItemWidth(260.0f);
        ImGui::Combo("Format", &exportFormatIdx_, formatLabels, IM_ARRAYSIZE(formatLabels));

        const char* resPresets[] = {
            "Source Resolution",
            "1080p (1920 x 1080)",
            "720p (1280 x 720)",
            "480p (854 x 480)",
            "360p (640 x 360)",
            "Custom"
        };
        ImGui::SetNextItemWidth(260.0f);
        if (ImGui::Combo("Resolution Preset", &exportResPresetIdx_, resPresets, IM_ARRAYSIZE(resPresets))) {
            switch (exportResPresetIdx_) {
                case 0:
                    exportWidth_ = std::max(64, input.mediaInfo.width > 0 ? input.mediaInfo.width : 1280);
                    exportHeight_ = std::max(64, input.mediaInfo.height > 0 ? input.mediaInfo.height : 720);
                    break;
                case 1:
                    exportWidth_ = 1920;
                    exportHeight_ = 1080;
                    break;
                case 2:
                    exportWidth_ = 1280;
                    exportHeight_ = 720;
                    break;
                case 3:
                    exportWidth_ = 854;
                    exportHeight_ = 480;
                    break;
                case 4:
                    exportWidth_ = 640;
                    exportHeight_ = 360;
                    break;
                default:
                    break;
            }
        }

        ImGui::BeginDisabled(exportResPresetIdx_ != 5);
        ImGui::SetNextItemWidth(120.0f);
        ImGui::InputInt("Width", &exportWidth_, 16, 64);
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::SetNextItemWidth(120.0f);
        ImGui::InputInt("Height", &exportHeight_, 16, 64);
        ImGui::EndDisabled();
        exportWidth_ = std::clamp(exportWidth_, 64, 3840);
        exportHeight_ = std::clamp(exportHeight_, 64, 2160);
        if (exportWidth_ % 2 != 0) exportWidth_ -= 1;
        if (exportHeight_ % 2 != 0) exportHeight_ -= 1;

        ImGui::BeginDisabled(isSingleImage);
        ImGui::SetNextItemWidth(120.0f);
        ImGui::InputFloat("FPS", &exportFps_, 1.0f, 5.0f, "%.2f");
        exportFps_ = std::clamp(exportFps_, 1.0f, 120.0f);
        ImGui::EndDisabled();

        ImGui::SameLine(0.0f, 14.0f);
        ImGui::BeginDisabled(!supportsBitrate);
        ImGui::SetNextItemWidth(130.0f);
        ImGui::InputInt("Bitrate (kbps)", &exportBitrateKbps_, 500, 2000);
        exportBitrateKbps_ = std::clamp(exportBitrateKbps_, 300, 50000);
        ImGui::EndDisabled();

        drawTechSliderInt("##ExportQuality", "Output Quality", &exportQuality_, 10, 100, "%d%%", 260.0f, input.fonts);

        const float maxDur = static_cast<float>(std::max(0.0, input.mediaInfo.durationSeconds));
        if (isSingleImage) {
            ImGui::SetNextItemWidth(140.0f);
            ImGui::InputFloat("Capture Time (s)", &exportStartSec_, 0.1f, 1.0f, "%.2f");
            exportStartSec_ = std::clamp(exportStartSec_, 0.0f, maxDur > 0.0f ? maxDur : 36000.0f);
            ImGui::SameLine(0.0f, 8.0f);
            if (ImGui::Button("USE PLAYHEAD")) {
                exportStartSec_ = static_cast<float>(std::max(0.0, input.stats.currentPtsSeconds));
            }
        } else {
            ImGui::SetNextItemWidth(120.0f);
            ImGui::InputFloat("Start (s)", &exportStartSec_, 0.5f, 5.0f, "%.2f");
            ImGui::SameLine(0.0f, 14.0f);
            ImGui::SetNextItemWidth(120.0f);
            ImGui::InputFloat("End (s)", &exportEndSec_, 0.5f, 5.0f, "%.2f");
            ImGui::SameLine(0.0f, 8.0f);
            if (ImGui::Button("FULL RANGE")) {
                exportStartSec_ = 0.0f;
                exportEndSec_ = maxDur;
            }
            exportStartSec_ = std::clamp(exportStartSec_, 0.0f, maxDur > 0.0f ? maxDur : 36000.0f);
            exportEndSec_ = std::clamp(exportEndSec_, exportStartSec_, maxDur > 0.0f ? maxDur : 36000.0f);
        }

        ImGui::Separator();

        // Compact AUDIO section
        const bool containerSupportsAudio =
            (selectedFmt == export_io::ExportFormat::MP4 || selectedFmt == export_io::ExportFormat::WebM);
        const bool canEnableAudio = containerSupportsAudio && input.mediaInfo.hasAudio;
        {
            ImDrawList* edl = ImGui::GetWindowDrawList();
            const ImVec2 hPos = ImGui::GetCursorScreenPos();
            edl->AddRectFilled(ImVec2(hPos.x, hPos.y + 2.0f), ImVec2(hPos.x + 3.0f, hPos.y + 14.0f), kColLime);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 8.0f);
            ImGui::TextColored(kText, "AUDIO");

            ImGui::SameLine(0.0f, 12.0f);
            if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                ImGui::PushFont(input.fonts->mono);
            }
            if (input.mediaInfo.hasAudio) {
                std::string codecUpper = input.mediaInfo.audioCodecName.empty() ? "AUDIO" : input.mediaInfo.audioCodecName;
                for (char& ch : codecUpper) {
                    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
                }
                char audioInfoBuf[96]{};
                std::snprintf(
                    audioInfoBuf,
                    sizeof(audioInfoBuf),
                    "%s // %d HZ // %d CH",
                    codecUpper.c_str(),
                    input.mediaInfo.audioSampleRate,
                    input.mediaInfo.audioChannels
                );
                ImGui::TextColored(canEnableAudio ? kLime : kTextSec, "%s", audioInfoBuf);
            } else {
                ImGui::TextColored(kTextSec, "NO AUDIO STREAM DETECTED");
            }
            if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                ImGui::PopFont();
            }
        }

        bool audioToggle = canEnableAudio ? exportIncludeAudio_ : false;
        ImGui::BeginDisabled(!canEnableAudio);
        if (ImGui::Checkbox("Include original audio", &audioToggle) && canEnableAudio) {
            exportIncludeAudio_ = audioToggle;
        }
        ImGui::EndDisabled();

        if (!containerSupportsAudio) {
            ImGui::TextColored(kTextSec, "Audio disabled: %s output does not carry audio.", export_io::exportFormatLabel(selectedFmt));
        } else if (!input.mediaInfo.hasAudio) {
            ImGui::TextColored(kTextSec, "Source media has no audio track. Export will produce video only.");
        } else if (!exportIncludeAudio_) {
            ImGui::TextColored(kTextSec, "Audio disabled: exported file will contain video only (no audio stream).");
        } else {
            const bool copyCompatible =
                (selectedFmt == export_io::ExportFormat::MP4 && input.mediaInfo.audioCodecName == "aac") ||
                (selectedFmt == export_io::ExportFormat::WebM && input.mediaInfo.audioCodecName == "opus");
            const char* targetCodecLabel = (selectedFmt == export_io::ExportFormat::MP4) ? "AAC" : "Opus";
            if (copyCompatible) {
                ImGui::TextColored(
                    kTextSec,
                    "Preserves original %s audio (stream copy when compatible) synced to range.",
                    targetCodecLabel
                );
            } else {
                ImGui::TextColored(
                    kTextSec,
                    "Preserves audio, encodes to %s, and synchronizes to exported timestamps.",
                    targetCodecLabel
                );
            }
        }

        ImGui::Separator();

        ImGui::TextColored(kTextSec, "DESTINATION FOLDER");
        ImGui::SetNextItemWidth(-95.0f);
        ImGui::InputText("##ExportDir", exportDirBuf_, sizeof(exportDirBuf_));
        ImGui::SameLine(0.0f, 6.0f);
        if (ImGui::Button("BROWSE...", ImVec2(85.0f, 0.0f))) {
            const std::string picked = browseForFolder(exportDirBuf_);
            if (!picked.empty()) {
                std::snprintf(exportDirBuf_, sizeof(exportDirBuf_), "%s", picked.c_str());
            }
        }

        ImGui::SetNextItemWidth(260.0f);
        ImGui::InputText("File / Sequence Name", exportNameBuf_, sizeof(exportNameBuf_));

        ImGui::EndDisabled();

        ImGui::Spacing();
        ImGui::Separator();

        if (isExporting || exp.completed || exp.cancelled || exp.failed) {
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, kLime);
            ImGui::ProgressBar(static_cast<float>(std::clamp(exp.fraction, 0.0, 1.0)), ImVec2(-1.0f, 18.0f));
            ImGui::PopStyleColor();
            if (exp.totalFramesEstimated > 0) {
                ImGui::Text(
                    "%s  |  Frame %llu / %llu  |  %.1fs elapsed",
                    exp.statusText.c_str(),
                    static_cast<unsigned long long>(exp.framesProcessed),
                    static_cast<unsigned long long>(exp.totalFramesEstimated),
                    exp.elapsedSeconds
                );
            } else {
                ImGui::Text("%s  |  %.1fs elapsed", exp.statusText.c_str(), exp.elapsedSeconds);
            }
            if (exp.completed && !exp.outputPath.empty()) {
                ImGui::TextColored(kLime, "SAVED // %s", exp.outputPath.c_str());
            }
        } else {
            ImGui::TextColored(kTextSec, "READY // LOCAL FFMPEG + OPENGL OFFLINE PIPELINE");
        }

        if (!exportLocalError_.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.40f, 0.35f, 1.0f), "%s", exportLocalError_.c_str());
        } else if (exp.failed && !exp.errorMessage.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.40f, 0.35f, 1.0f), "%s", exp.errorMessage.c_str());
        } else if (exp.cancelled) {
            ImGui::TextColored(kLime, "Export cancelled and temporary output cleaned up.");
        }

        ImGui::Spacing();
        if (isExporting) {
            if (ImGui::Button("CANCEL EXPORT", ImVec2(140.0f, 32.0f))) {
                if (callbacks.onCancelExport) {
                    callbacks.onCancelExport();
                }
            }
        } else {
            ImGui::BeginDisabled(!input.mediaInfo.loaded);
            if (drawLimeButton("START EXPORT   ", ImVec2(148.0f, 32.0f), true, input.fonts)) {
                exportLocalError_.clear();
                if (exportDirBuf_[0] == '\0' || exportNameBuf_[0] == '\0') {
                    exportLocalError_ = "Please provide a valid destination folder and output filename.";
                } else if (!isSingleImage && exportEndSec_ <= exportStartSec_) {
                    exportLocalError_ = "End time must be greater than start time.";
                } else if (callbacks.onStartExport) {
                    export_io::ExportJobConfig job;
                    job.sourceVideoPath = input.mediaInfo.filePath;
                    job.outputDirectory = exportDirBuf_;
                    job.baseFileName = exportNameBuf_;
                    job.format = selectedFmt;
                    job.outputWidth = exportWidth_;
                    job.outputHeight = exportHeight_;
                    job.fps = static_cast<double>(exportFps_);
                    job.bitrateKbps = exportBitrateKbps_;
                    job.qualityPercent = exportQuality_;
                    job.startTimeSeconds = static_cast<double>(exportStartSec_);
                    job.endTimeSeconds = isSingleImage
                        ? static_cast<double>(exportStartSec_) + 0.1
                        : static_cast<double>(exportEndSec_);
                    job.includeAudio = exportIncludeAudio_ && supportsAudio;
                    job.rendererConfig = config.renderer;
                    job.asciiConfig = config.ascii;
                    job.effectsConfig = config.effects;
                    callbacks.onStartExport(job);
                }
            }
            ImGui::EndDisabled();
        }

        ImGui::SameLine(0.0f, 10.0f);
        ImGui::BeginDisabled(isExporting);
        if (ImGui::Button("CLOSE", ImVec2(90.0f, 32.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();

        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(4);
}

void MainWindow::renderDiagnosticsWindow(
    core::AppConfig& config,
    const UiFrameInput& input
) {
    ImGui::SetNextWindowSize(ImVec2(420.0f, 530.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(20.0f, 102.0f), ImGuiCond_FirstUseEver);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 3.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 6.0f));

    if (ImGui::Begin("DEVELOPER DIAGNOSTICS // PRISM v1.1", &showDiagnosticsWindow_)) {
        drawSectionHeading("01 //", "ENGINE COMPARISON & VIEW MODE", input.fonts);

        if (drawTechSegmentedButton("  PRISM v1.1", !config.renderer.useLegacyRenderer, ImVec2(132.0f, 26.0f), true)) {
            config.renderer.useLegacyRenderer = false;
        }
        ImGui::SameLine(0.0f, 6.0f);
        if (drawTechSegmentedButton("  LEGACY v1.0", config.renderer.useLegacyRenderer, ImVec2(132.0f, 26.0f), true)) {
            config.renderer.useLegacyRenderer = true;
        }
        setTooltipIfHovered("A/B toggle between PRISM v1.1 intelligent glyph matcher and Legacy v1.0 baseline");

        static constexpr std::array<const char*, 7> kDiagModes = {
            "Normal Output",
            "Original Frame",
            "Current Glyphs (ASCII)",
            "Luminance Map",
            "Edge & Orientation Map",
            "Glyph Coverage Map",
            "Source vs Rendered Luma"
        };
        int viewIdx = std::clamp(config.renderer.diagnosticViewMode, 0, 6);
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::Combo("##DiagViewMode", &viewIdx, kDiagModes.data(), static_cast<int>(kDiagModes.size()))) {
            config.renderer.diagnosticViewMode = viewIdx;
        }
        setTooltipIfHovered("Switch live viewport diagnostic visualization map");

        drawSectionHeading("02 //", "GLYPH & TONAL STATISTICS", input.fonts);
        const auto& d = input.diagnostics;
        if (!d.valid || !input.mediaInfo.loaded) {
            ImGui::TextColored(kTextSec, "Load a video frame to inspect live glyph & luminance statistics.");
        } else {
            if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                ImGui::PushFont(input.fonts->mono);
            }
            ImGui::Text(
                "ENGINE: %s  |  GRID: %dx%d (%d CELLS)",
                d.legacyRenderer ? "LEGACY v1.0" : "PRISM v1.1",
                d.columns,
                d.rows,
                d.totalCells
            );
            ImGui::Text(
                "UNIQUE: %d / %d  |  AVG COV: %.1f%%  |  TOP: %.1f%%",
                d.uniqueGlyphsUsed,
                d.availableGlyphs,
                d.averageGlyphCoverage * 100.0f,
                d.topGlyphPercentage
            );
            ImGui::Text(
                "LUMA (SRC/REN): %.3f / %.3f  |  MAE: %.3f  |  r: %.3f",
                d.meanSourceLuma,
                d.meanRenderedLuma,
                d.lumaMeanAbsError,
                d.lumaCorrelation
            );
            if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                ImGui::PopFont();
            }

            if (!d.glyphHistogram.empty()) {
                ImGui::TextColored(kTextSec, "GLYPH SELECTION HISTOGRAM (DENSITY ORDERED):");
                ImGui::PlotHistogram(
                    "##GlyphHist",
                    d.glyphHistogram.data(),
                    static_cast<int>(d.glyphHistogram.size()),
                    0,
                    nullptr,
                    0.0f,
                    std::max(0.05f, d.topGlyphPercentage / 100.0f),
                    ImVec2(-1.0f, 62.0f)
                );
            }

            if (!d.topGlyphs.empty()) {
                ImGui::TextColored(kTextSec, "MOST FREQUENTLY SELECTED GLYPHS:");
                const std::size_t showCount = std::min<std::size_t>(8, d.topGlyphs.size());
                if (ImGui::BeginTable("##TopGlyphs", 4, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg)) {
                    ImGui::TableSetupColumn("GLYPH", ImGuiTableColumnFlags_WidthFixed, 92.0f);
                    ImGui::TableSetupColumn("SHARE");
                    ImGui::TableSetupColumn("COUNT");
                    ImGui::TableSetupColumn("INK %");
                    ImGui::TableHeadersRow();
                    for (std::size_t i = 0; i < showCount; ++i) {
                        const auto& g = d.topGlyphs[i];
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(g.label.c_str());
                        ImGui::TableSetColumnIndex(1);
                        ImGui::Text("%.1f%%", g.percentage);
                        ImGui::TableSetColumnIndex(2);
                        ImGui::Text("%u", g.count);
                        ImGui::TableSetColumnIndex(3);
                        ImGui::Text("%.1f%%", g.inkCoverage * 100.0f);
                    }
                    ImGui::EndTable();
                }
            }

            drawSectionHeading("03 //", "SOURCE VS RENDERED LUMINANCE ZONES", input.fonts);
            static constexpr std::array<const char*, 5> kZoneNames = {
                "DEEP SHADOWS (0.0-0.2)",
                "DARK MID     (0.2-0.4)",
                "MIDTONES     (0.4-0.6)",
                "BRIGHT MID   (0.6-0.8)",
                "HIGHLIGHTS   (0.8-1.0)"
            };
            if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                ImGui::PushFont(input.fonts->mono);
            }
            for (int z = 0; z < 5; ++z) {
                ImGui::Text("%s: SRC %4.1f%% | REN %4.1f%%",
                    kZoneNames[static_cast<std::size_t>(z)],
                    d.sourceLumaZones[static_cast<std::size_t>(z)] * 100.0f,
                    d.renderedLumaZones[static_cast<std::size_t>(z)] * 100.0f
                );
            }
            if (input.fonts != nullptr && input.fonts->mono != nullptr) {
                ImGui::PopFont();
            }
        }
    }
    ImGui::End();

    if (!showDiagnosticsWindow_) {
        config.renderer.diagnosticViewMode = 0;
        config.renderer.useLegacyRenderer = false;
    }

    ImGui::PopStyleVar(4);
}

}  // namespace prism::ui
