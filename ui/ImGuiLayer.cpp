#include "ui/ImGuiLayer.hpp"

#include "utils/Log.hpp"
#include "utils/Paths.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <filesystem>

namespace prism::ui {

ImGuiLayer::~ImGuiLayer() {
    shutdown();
}

utils::Result<void> ImGuiLayer::initialize(GLFWwindow* window, float dpiScale) {
    if (initialized_) {
        return utils::Result<void>::ok();
    }
    if (window == nullptr) {
        return utils::Error{
            .code = utils::ErrorCode::GraphicsInitFailed,
            .message = "Cannot initialize ImGuiLayer with null GLFWwindow",
            .context = "ImGuiLayer::initialize"
        };
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;

    loadFonts(dpiScale);
    applyPrismTheme(dpiScale);

    if (!ImGui_ImplGlfw_InitForOpenGL(window, true)) {
        ImGui::DestroyContext();
        return utils::Error{
            .code = utils::ErrorCode::GraphicsInitFailed,
            .message = "ImGui_ImplGlfw_InitForOpenGL failed",
            .context = "ImGuiLayer::initialize"
        };
    }

    if (!ImGui_ImplOpenGL3_Init("#version 460")) {
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        return utils::Error{
            .code = utils::ErrorCode::GraphicsInitFailed,
            .message = "ImGui_ImplOpenGL3_Init failed",
            .context = "ImGuiLayer::initialize"
        };
    }

    initialized_ = true;
    PRISM_LOG_INFO("ui", "Dear ImGui {} initialized (NEXUS industrial theme, DPI {:.2f})", IMGUI_VERSION, dpiScale);
    return utils::Result<void>::ok();
}

void ImGuiLayer::shutdown() noexcept {
    if (!initialized_) {
        return;
    }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    fonts_ = {};
    initialized_ = false;
}

void ImGuiLayer::beginFrame() const {
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void ImGuiLayer::endFrame(GLFWwindow* window) const {
    (void)window;
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

void ImGuiLayer::clearMousePressState() const noexcept {
    if (!initialized_) {
        return;
    }
    ImGui::GetIO().AddMouseButtonEvent(0, false);
}

void ImGuiLayer::loadFonts(float dpiScale) {
    ImGuiIO& io = ImGui::GetIO();
    const float bodySize = 14.5f * dpiScale;

    auto tryLoad = [&](const std::filesystem::path& path, float pxSize, float oversampleH = 2.0f) -> ImFont* {
        if (path.empty() || !std::filesystem::exists(path)) {
            return nullptr;
        }
        ImFontConfig cfg;
        cfg.OversampleH = static_cast<int>(oversampleH);
        cfg.OversampleV = 2;
        cfg.PixelSnapH = true;
        return io.Fonts->AddFontFromFileTTF(path.string().c_str(), pxSize, &cfg);
    };

    const auto interPath = utils::Paths::resolveAssetPath("fonts/Inter-Variable.ttf");
    const auto bebasPath = utils::Paths::resolveAssetPath("fonts/BebasNeue-Regular.ttf");
    const auto oswaldPath = utils::Paths::resolveAssetPath("fonts/Oswald-Variable.ttf");

    // 1. Clean UI sans-serif (Inter SIL OFL, with Segoe UI fallback)
    fonts_.regular = tryLoad(interPath, bodySize);
#ifdef _WIN32
    if (fonts_.regular == nullptr) {
        fonts_.regular = tryLoad("C:/Windows/Fonts/segoeui.ttf", bodySize);
    }
    fonts_.bold = tryLoad("C:/Windows/Fonts/segoeuib.ttf", bodySize);
    fonts_.mono = tryLoad("C:/Windows/Fonts/consola.ttf", 13.0f * dpiScale);
#endif
    if (fonts_.bold == nullptr) {
        fonts_.bold = tryLoad(interPath, bodySize + 0.5f);
    }

    // 2. Condensed uppercase display font (Bebas Neue SIL OFL, with Oswald / Impact fallback)
    const std::filesystem::path displayFontPath = std::filesystem::exists(bebasPath)
        ? bebasPath
        : (std::filesystem::exists(oswaldPath)
               ? oswaldPath
               : std::filesystem::path("C:/Windows/Fonts/impact.ttf"));

    fonts_.section = tryLoad(displayFontPath, 18.0f * dpiScale);
    fonts_.title = tryLoad(displayFontPath, 24.5f * dpiScale);
    fonts_.hero = tryLoad(displayFontPath, 62.0f * dpiScale, 3.0f);

    if (fonts_.regular == nullptr) {
        fonts_.regular = io.Fonts->AddFontDefault();
    }
    if (fonts_.bold == nullptr) {
        fonts_.bold = fonts_.regular;
    }
    if (fonts_.section == nullptr) {
        fonts_.section = fonts_.bold;
    }
    if (fonts_.title == nullptr) {
        fonts_.title = fonts_.section;
    }
    if (fonts_.hero == nullptr) {
        fonts_.hero = fonts_.title;
    }
    if (fonts_.mono == nullptr) {
        fonts_.mono = fonts_.regular;
    }
    io.FontDefault = fonts_.regular;
}

void ImGuiLayer::applyPrismTheme(float dpiScale) {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();

    // Sharp industrial architectural geometry
    style.WindowRounding = 0.0f;
    style.ChildRounding = 2.0f;
    style.FrameRounding = 2.0f;
    style.PopupRounding = 3.0f;
    style.ScrollbarRounding = 1.0f;
    style.GrabRounding = 1.0f;
    style.TabRounding = 2.0f;

    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;
    style.TabBorderSize = 1.0f;
    style.ScrollbarSize = 8.0f;
    style.GrabMinSize = 9.0f;

    style.WindowPadding = ImVec2(12.0f, 10.0f);
    style.FramePadding = ImVec2(9.0f, 5.0f);
    style.ItemSpacing = ImVec2(8.0f, 7.0f);
    style.ItemInnerSpacing = ImVec2(6.0f, 4.0f);

    if (dpiScale > 1.01f) {
        style.ScaleAllSizes(dpiScale);
    }

    // NEXUS Industrial Palette
    constexpr ImVec4 kBg        = ImVec4(0.0314f, 0.0353f, 0.0314f, 1.00f); // #080908
    constexpr ImVec4 kSurface   = ImVec4(0.0784f, 0.0863f, 0.0745f, 1.00f); // #141613
    constexpr ImVec4 kElevated  = ImVec4(0.1137f, 0.1255f, 0.1020f, 1.00f); // #1D201A
    constexpr ImVec4 kHover     = ImVec4(0.1529f, 0.1686f, 0.1373f, 1.00f); // #272B23
    constexpr ImVec4 kBorder    = ImVec4(0.1882f, 0.2000f, 0.1608f, 1.00f); // #303329
    constexpr ImVec4 kText      = ImVec4(0.9569f, 0.9569f, 0.9412f, 1.00f); // #F4F4F0
    constexpr ImVec4 kTextSec   = ImVec4(0.5725f, 0.5843f, 0.5451f, 1.00f); // #92958B
    constexpr ImVec4 kLime      = ImVec4(0.8431f, 1.0000f, 0.0000f, 1.00f); // #D7FF00
    constexpr ImVec4 kLimeSoft  = ImVec4(0.8431f, 1.0000f, 0.0000f, 0.85f);

    auto& c = style.Colors;
    c[ImGuiCol_WindowBg]              = kBg;
    c[ImGuiCol_ChildBg]               = kSurface;
    c[ImGuiCol_PopupBg]               = ImVec4(0.055f, 0.060f, 0.052f, 0.99f);
    c[ImGuiCol_Border]                = kBorder;
    c[ImGuiCol_BorderShadow]          = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);

    c[ImGuiCol_Text]                  = kText;
    c[ImGuiCol_TextDisabled]          = kTextSec;

    c[ImGuiCol_FrameBg]               = kElevated;
    c[ImGuiCol_FrameBgHovered]        = kHover;
    c[ImGuiCol_FrameBgActive]         = ImVec4(0.184f, 0.204f, 0.165f, 1.00f);

    c[ImGuiCol_TitleBg]               = kBg;
    c[ImGuiCol_TitleBgActive]         = kSurface;
    c[ImGuiCol_TitleBgCollapsed]      = kBg;

    c[ImGuiCol_Button]                = kElevated;
    c[ImGuiCol_ButtonHovered]         = kHover;
    c[ImGuiCol_ButtonActive]          = ImVec4(0.220f, 0.243f, 0.192f, 1.00f);

    c[ImGuiCol_Header]                = kElevated;
    c[ImGuiCol_HeaderHovered]         = kHover;
    c[ImGuiCol_HeaderActive]          = ImVec4(0.220f, 0.243f, 0.192f, 1.00f);

    c[ImGuiCol_CheckMark]             = kLime;
    c[ImGuiCol_SliderGrab]            = kLimeSoft;
    c[ImGuiCol_SliderGrabActive]      = kLime;
    c[ImGuiCol_PlotHistogram]         = kLimeSoft;
    c[ImGuiCol_PlotHistogramHovered]  = kLime;

    c[ImGuiCol_Separator]             = kBorder;
    c[ImGuiCol_SeparatorHovered]      = kLimeSoft;
    c[ImGuiCol_SeparatorActive]       = kLime;

    c[ImGuiCol_ScrollbarBg]           = kBg;
    c[ImGuiCol_ScrollbarGrab]         = kBorder;
    c[ImGuiCol_ScrollbarGrabHovered]  = kTextSec;
    c[ImGuiCol_ScrollbarGrabActive]   = kLime;

    c[ImGuiCol_Tab]                   = kSurface;
    c[ImGuiCol_TabHovered]            = kHover;
    c[ImGuiCol_TabActive]             = kElevated;
    c[ImGuiCol_TabSelectedOverline]   = kLime;
    c[ImGuiCol_TableHeaderBg]         = kElevated;
    c[ImGuiCol_TableBorderStrong]     = kBorder;
    c[ImGuiCol_TableBorderLight]      = ImVec4(0.141f, 0.153f, 0.125f, 1.00f);
    c[ImGuiCol_NavHighlight]          = kLime;
    c[ImGuiCol_ModalWindowDimBg]      = ImVec4(0.015f, 0.018f, 0.015f, 0.78f);
}

}  // namespace prism::ui
