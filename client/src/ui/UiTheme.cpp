#include "ui/UiTheme.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>

#include <Windows.h>

#include <imgui.h>
#include <spdlog/spdlog.h>

namespace ra::client::ui {
namespace {

Palette g_palette;
Fonts g_fonts;

std::array<float, 8> g_alphaStack{};
int g_alphaDepth = 0;

ImU32 MakeColor(int r, int g, int b, int a) {
    return IM_COL32(r, g, b, a);
}

Palette MakeLight() {
    Palette p;
    p.canvas = MakeColor(255, 255, 255, 255);
    p.surface = MakeColor(255, 255, 255, 255);
    p.surfaceMuted = MakeColor(245, 246, 248, 255);
    p.surfaceHover = MakeColor(237, 239, 243, 255);
    p.hairline = MakeColor(235, 237, 241, 255);
    p.hairlineStrong = MakeColor(220, 223, 229, 255);
    p.text = MakeColor(15, 17, 21, 255);
    p.textDim = MakeColor(95, 102, 115, 255);
    p.textFaint = MakeColor(150, 157, 168, 255);
    p.ink = MakeColor(17, 19, 24, 255);
    p.inkHover = MakeColor(38, 42, 50, 255);
    p.onInk = MakeColor(255, 255, 255, 255);
    p.accent = MakeColor(10, 132, 255, 255);
    p.accentSoft = MakeColor(232, 242, 255, 255);
    p.success = MakeColor(18, 161, 80, 255);
    p.successSoft = MakeColor(232, 247, 238, 255);
    p.warning = MakeColor(186, 104, 8, 255);
    p.warningSoft = MakeColor(253, 245, 230, 255);
    p.danger = MakeColor(214, 52, 44, 255);
    p.dangerSoft = MakeColor(253, 238, 237, 255);
    p.overlay = MakeColor(13, 15, 19, 92);
    p.shadow = MakeColor(20, 24, 32, 255);
    p.dark = false;
    return p;
}

Palette MakeDark() {
    Palette p;
    p.canvas = MakeColor(10, 11, 14, 255);
    p.surface = MakeColor(18, 20, 24, 255);
    p.surfaceMuted = MakeColor(25, 27, 32, 255);
    p.surfaceHover = MakeColor(32, 35, 41, 255);
    p.hairline = MakeColor(33, 36, 42, 255);
    p.hairlineStrong = MakeColor(46, 50, 58, 255);
    p.text = MakeColor(242, 244, 247, 255);
    p.textDim = MakeColor(152, 160, 172, 255);
    p.textFaint = MakeColor(96, 103, 115, 255);
    p.ink = MakeColor(245, 246, 248, 255);
    p.inkHover = MakeColor(255, 255, 255, 255);
    p.onInk = MakeColor(12, 13, 16, 255);
    p.accent = MakeColor(64, 156, 255, 255);
    p.accentSoft = MakeColor(26, 44, 66, 255);
    p.success = MakeColor(61, 197, 122, 255);
    p.successSoft = MakeColor(22, 46, 33, 255);
    p.warning = MakeColor(230, 160, 60, 255);
    p.warningSoft = MakeColor(56, 42, 20, 255);
    p.danger = MakeColor(240, 100, 92, 255);
    p.dangerSoft = MakeColor(60, 26, 26, 255);
    p.overlay = MakeColor(0, 0, 0, 150);
    p.shadow = MakeColor(0, 0, 0, 255);
    p.dark = true;
    return p;
}

// 字形范围要覆盖界面里出现的标点（·—…→✓ 等），否则会显示成问号。
ImVector<ImWchar>& GlyphRanges() {
    static ImVector<ImWchar> ranges;
    static bool built = false;
    if (!built) {
        built = true;
        ImGuiIO& io = ImGui::GetIO();
        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
        builder.AddText(
            "·—…“”‘’～×÷±→←↑↓•✓✕…°©®™€£¥℃"
            "─│┌┐└┘├┤┬┴┼");
        builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
        builder.BuildRanges(&ranges);
    }
    return ranges;
}

ImFont* LoadFontFile(const std::filesystem::path& path, float size, bool* ok) {
    if (!std::filesystem::exists(path)) {
        return nullptr;
    }
    ImFontConfig config;
    config.OversampleH = 2;
    config.OversampleV = 1;
    config.PixelSnapH = false;
    config.GlyphRanges = GlyphRanges().Data;
    config.FontNo = 0;
    ImFont* font = ImGui::GetIO().Fonts->AddFontFromFileTTF(
        path.string().c_str(), size, &config);
    if (font != nullptr) {
        *ok = true;
        spdlog::debug("UI font: {} @ {:.0f}", path.string(), size);
    }
    return font;
}

// 字体按用途各加载一份，避免 1.92 以前的版本缺少 PushFont(font, size)。
ImFont* LoadFamily(const std::array<std::filesystem::path, 3>& candidates, float size) {
    bool ok = false;
    for (const auto& candidate : candidates) {
        if (ImFont* font = LoadFontFile(candidate, size, &ok)) {
            return font;
        }
    }
    return nullptr;
}

}  // namespace

ImU32 Rgba(int r, int g, int b, int a) {
    return MakeColor(r, g, b, a);
}

ImU32 Alpha(ImU32 color, float alpha) {
    const float clamped = std::clamp(alpha, 0.0f, 1.0f);
    const ImU32 a = static_cast<ImU32>(((color >> IM_COL32_A_SHIFT) & 0xFF) *
                                       clamped);
    return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

ImU32 Mix(ImU32 from, ImU32 to, float t) {
    const float k = std::clamp(t, 0.0f, 1.0f);
    const int r = static_cast<int>(((from >> IM_COL32_R_SHIFT) & 0xFF) * (1 - k) +
                                   ((to >> IM_COL32_R_SHIFT) & 0xFF) * k);
    const int g = static_cast<int>(((from >> IM_COL32_G_SHIFT) & 0xFF) * (1 - k) +
                                   ((to >> IM_COL32_G_SHIFT) & 0xFF) * k);
    const int b = static_cast<int>(((from >> IM_COL32_B_SHIFT) & 0xFF) * (1 - k) +
                                   ((to >> IM_COL32_B_SHIFT) & 0xFF) * k);
    const int a = static_cast<int>(((from >> IM_COL32_A_SHIFT) & 0xFF) * (1 - k) +
                                   ((to >> IM_COL32_A_SHIFT) & 0xFF) * k);
    return MakeColor(r, g, b, a);
}

ImVec4 Vec4(ImU32 color, float alphaScale) {
    return ImVec4(((color >> IM_COL32_R_SHIFT) & 0xFF) / 255.0f,
                  ((color >> IM_COL32_G_SHIFT) & 0xFF) / 255.0f,
                  ((color >> IM_COL32_B_SHIFT) & 0xFF) / 255.0f,
                  (((color >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f) * alphaScale);
}

void PushContentAlpha(float alpha) {
    const float base = ContentAlpha();
    if (g_alphaDepth + 1 < static_cast<int>(g_alphaStack.size())) {
        g_alphaStack[++g_alphaDepth] = base * std::clamp(alpha, 0.0f, 1.0f);
    }
}

void PopContentAlpha() {
    if (g_alphaDepth > 0) {
        --g_alphaDepth;
    }
}

float ContentAlpha() {
    return g_alphaDepth == 0 ? 1.0f : g_alphaStack[g_alphaDepth];
}

ImU32 A(ImU32 color) {
    const float alpha = ContentAlpha();
    return alpha >= 0.999f ? color : Alpha(color, alpha);
}

const Palette& Colors() {
    return g_palette;
}

const Fonts& FontsRef() {
    return g_fonts;
}

void LoadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    wchar_t windowsDirectory[MAX_PATH]{};
    const UINT length = ::GetWindowsDirectoryW(windowsDirectory, MAX_PATH);
    std::filesystem::path fontDirectory;
    if (length > 0 && length < MAX_PATH) {
        fontDirectory = std::filesystem::path(windowsDirectory) / L"Fonts";
    }

    const std::filesystem::path regular[] = {
        fontDirectory / L"msyh.ttc", fontDirectory / L"msyh.ttf",
        fontDirectory / L"simhei.ttf", fontDirectory / L"segoeui.ttf"};
    const std::filesystem::path bold[] = {
        fontDirectory / L"msyhbd.ttc", fontDirectory / L"msyhbd.ttf",
        fontDirectory / L"simhei.ttf", fontDirectory / L"segoeuib.ttf"};

    auto pick = [](const std::filesystem::path* list, std::size_t count)
        -> std::array<std::filesystem::path, 3> {
        std::array<std::filesystem::path, 3> result{};
        for (std::size_t i = 0; i < 3 && i < count; ++i) {
            result[i] = list[i];
        }
        return result;
    };
    const auto regularSet = pick(regular, std::size(regular));
    const auto boldSet = pick(bold, std::size(bold));

    g_fonts.small = LoadFamily(regularSet, 13.0f);
    g_fonts.body = LoadFamily(regularSet, 16.0f);
    g_fonts.bodyStrong = LoadFamily(boldSet, 16.0f);
    g_fonts.heading = LoadFamily(boldSet, 26.0f);
    g_fonts.display = LoadFamily(boldSet, 40.0f);

    if (g_fonts.body == nullptr) {
        g_fonts.body = io.Fonts->AddFontDefault();
    }
    if (g_fonts.small == nullptr) {
        g_fonts.small = g_fonts.body;
    }
    if (g_fonts.bodyStrong == nullptr) {
        g_fonts.bodyStrong = g_fonts.body;
    }
    if (g_fonts.heading == nullptr) {
        g_fonts.heading = g_fonts.body;
    }
    if (g_fonts.display == nullptr) {
        g_fonts.display = g_fonts.heading;
    }
    io.FontDefault = g_fonts.body;
}

void ApplyTheme(bool dark, std::uint32_t accentColor) {
    g_palette = dark ? MakeDark() : MakeLight();

    // 配置里的强调色只用于焦点环、选中态和少量点缀；主按钮保持墨色。
    const ImU32 configured = MakeColor((accentColor >> 16) & 0xFF,
                                       (accentColor >> 8) & 0xFF,
                                       accentColor & 0xFF, 255);
    g_palette.accent = dark ? Mix(configured, MakeColor(255, 255, 255, 255), 0.18f)
                            : configured;
    g_palette.accentSoft = dark
        ? Mix(g_palette.surface, g_palette.accent, 0.22f)
        : Mix(MakeColor(255, 255, 255, 255), g_palette.accent, 0.10f);

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 16.0f;
    style.ChildRounding = 14.0f;
    style.FrameRounding = 10.0f;
    style.PopupRounding = 16.0f;
    style.ScrollbarRounding = 12.0f;
    style.GrabRounding = 10.0f;
    style.TabRounding = 10.0f;
    style.WindowPadding = ImVec2(0.0f, 0.0f);
    style.FramePadding = ImVec2(14.0f, 11.0f);
    style.ItemSpacing = ImVec2(8.0f, 8.0f);
    style.ItemInnerSpacing = ImVec2(8.0f, 6.0f);
    style.WindowBorderSize = 0.0f;
    style.FrameBorderSize = 0.0f;
    style.PopupBorderSize = 1.0f;
    style.ScrollbarSize = 10.0f;
    style.GrabMinSize = 16.0f;
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text] = Vec4(g_palette.text);
    colors[ImGuiCol_TextDisabled] = Vec4(g_palette.textFaint);
    colors[ImGuiCol_WindowBg] = Vec4(g_palette.canvas);
    colors[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_PopupBg] = Vec4(g_palette.surface);
    colors[ImGuiCol_Border] = Vec4(g_palette.hairlineStrong);
    colors[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_FrameBg] = Vec4(g_palette.surfaceMuted);
    colors[ImGuiCol_FrameBgHovered] = Vec4(g_palette.surfaceHover);
    colors[ImGuiCol_FrameBgActive] = Vec4(g_palette.surfaceMuted);
    colors[ImGuiCol_TitleBg] = Vec4(g_palette.surface);
    colors[ImGuiCol_TitleBgActive] = Vec4(g_palette.surface);
    colors[ImGuiCol_TitleBgCollapsed] = Vec4(g_palette.surface);
    colors[ImGuiCol_MenuBarBg] = Vec4(g_palette.surface);
    colors[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_ScrollbarGrab] = Vec4(g_palette.hairlineStrong);
    colors[ImGuiCol_ScrollbarGrabHovered] = Vec4(g_palette.textFaint);
    colors[ImGuiCol_ScrollbarGrabActive] = Vec4(g_palette.textDim);
    colors[ImGuiCol_CheckMark] = Vec4(g_palette.accent);
    colors[ImGuiCol_SliderGrab] = Vec4(g_palette.ink);
    colors[ImGuiCol_SliderGrabActive] = Vec4(g_palette.inkHover);
    colors[ImGuiCol_Button] = Vec4(g_palette.surfaceMuted);
    colors[ImGuiCol_ButtonHovered] = Vec4(g_palette.surfaceHover);
    colors[ImGuiCol_ButtonActive] = Vec4(g_palette.surfaceHover);
    colors[ImGuiCol_Header] = Vec4(g_palette.surfaceMuted);
    colors[ImGuiCol_HeaderHovered] = Vec4(g_palette.surfaceHover);
    colors[ImGuiCol_HeaderActive] = Vec4(g_palette.surfaceHover);
    colors[ImGuiCol_Separator] = Vec4(g_palette.hairline);
    colors[ImGuiCol_SeparatorHovered] = Vec4(g_palette.hairlineStrong);
    colors[ImGuiCol_SeparatorActive] = Vec4(g_palette.hairlineStrong);
    colors[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_Tab] = Vec4(g_palette.surfaceMuted);
    colors[ImGuiCol_TabHovered] = Vec4(g_palette.surfaceHover);
    colors[ImGuiCol_TabSelected] = Vec4(g_palette.surfaceMuted);
    colors[ImGuiCol_TextSelectedBg] = Vec4(Alpha(g_palette.accent, 0.22f));
    colors[ImGuiCol_ModalWindowDimBg] = Vec4(g_palette.overlay);
    colors[ImGuiCol_NavCursor] = Vec4(Alpha(g_palette.accent, 0.45f));
    colors[ImGuiCol_DragDropTarget] = Vec4(g_palette.accent);
}

void RefreshTheme(bool dark, std::uint32_t accentColor) {
    ApplyTheme(dark, accentColor);
    ImGui::GetStyle().Colors[ImGuiCol_Text] = Vec4(g_palette.text);
}

}  // namespace ra::client::ui
