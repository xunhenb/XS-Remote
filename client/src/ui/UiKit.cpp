#include "ui/UiKit.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <imgui.h>

namespace ra::client::ui {
namespace {

double g_time = 0.0;
float g_dt = 1.0f / 60.0f;

struct RippleInstance {
    ImGuiID id = 0;
    ImVec2 center;
    ImVec2 min;
    ImVec2 max;
    float rounding = 0.0f;
    double start = 0.0;
};

std::vector<RippleInstance> g_ripples;
std::unordered_map<ImGuiID, float> g_animations;

constexpr float kRippleLife = 0.55f;

void SpawnRipple(ImGuiID id, ImVec2 center, ImVec2 min, ImVec2 max, float rounding) {
    if (g_ripples.size() > 64) {
        g_ripples.erase(g_ripples.begin());
    }
    RippleInstance ripple;
    ripple.id = id;
    ripple.center = center;
    ripple.min = min;
    ripple.max = max;
    ripple.rounding = rounding;
    ripple.start = g_time;
    g_ripples.push_back(ripple);
}

void DrawRipples(ImDrawList* drawList, ImGuiID id, ImVec2 min, ImVec2 max,
                 float rounding, ImU32 color) {
    (void)rounding;
    const float alphaScale = ContentAlpha();
    for (const auto& ripple : g_ripples) {
        if (ripple.id != id) {
            continue;
        }
        const float progress =
            static_cast<float>((g_time - ripple.start) / kRippleLife);
        if (progress < 0.0f || progress >= 1.0f) {
            continue;
        }
        const float eased = EaseOutCubic(progress);
        const float maxRadius = std::max(max.x - min.x, max.y - min.y) * 0.85f;
        const float radius = Lerp(5.0f, maxRadius, eased);
        const float alpha = (1.0f - progress) * (1.0f - progress);
        drawList->PushClipRect(min, max, true);
        drawList->AddCircleFilled(ripple.center, radius,
                                  Alpha(color, alpha * 0.5f * alphaScale), 48);
        drawList->PopClipRect();
    }
}

void PruneRipples() {
    g_ripples.erase(
        std::remove_if(g_ripples.begin(), g_ripples.end(),
                       [](const RippleInstance& ripple) {
                           return g_time - ripple.start > kRippleLife;
                       }),
        g_ripples.end());
}

ImU32 TextColor() {
    return Colors().text;
}

ImU32 alphaOf(ImU32 color) {
    return (color >> IM_COL32_A_SHIFT) & 0xFF;
}

void TextV(const char* fmt, va_list args, ImU32 color, ImFont* font) {
    char buffer[1024];
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    if (font != nullptr) {
        ImGui::PushFont(font);
    }
    ImGui::PushStyleColor(ImGuiCol_Text, Vec4(A(color)));
    ImGui::TextUnformatted(buffer);
    ImGui::PopStyleColor();
    if (font != nullptr) {
        ImGui::PopFont();
    }
}

float TextWidthOf(ImFont* font, const char* text) {
    if (font == nullptr) {
        font = FontsRef().body;
    }
    ImGui::PushFont(font);
    const float width = ImGui::CalcTextSize(text).x;
    ImGui::PopFont();
    return width;
}

}  // namespace

// -----------------------------------------------------------------------------
// 动效
// -----------------------------------------------------------------------------
float EaseOutCubic(float t) {
    const float x = 1.0f - std::clamp(t, 0.0f, 1.0f);
    return 1.0f - x * x * x;
}

float EaseOutQuint(float t) {
    const float x = 1.0f - std::clamp(t, 0.0f, 1.0f);
    return 1.0f - x * x * x * x * x;
}

float EaseOutExpo(float t) {
    const float x = std::clamp(t, 0.0f, 1.0f);
    return x >= 0.999f ? 1.0f : 1.0f - std::pow(2.0f, -10.0f * x);
}

float EaseInOutCubic(float t) {
    const float x = std::clamp(t, 0.0f, 1.0f);
    return x < 0.5f ? 4.0f * x * x * x
                    : 1.0f - std::pow(-2.0f * x + 2.0f, 3.0f) * 0.5f;
}

float EaseOutBack(float t) {
    constexpr float c1 = 1.70158f;
    constexpr float c3 = c1 + 1.0f;
    const float x = std::clamp(t, 0.0f, 1.0f);
    const float p = x - 1.0f;
    return 1.0f + c3 * p * p * p + c1 * p * p;
}

float Lerp(float a, float b, float t) {
    return a + (b - a) * std::clamp(t, 0.0f, 1.0f);
}

void BeginFrame() {
    g_time = ImGui::GetTime();
    g_dt = std::clamp(ImGui::GetIO().DeltaTime, 1.0f / 240.0f, 1.0f / 15.0f);
    PruneRipples();
}

float Dt() {
    return g_dt;
}

float Now() {
    return static_cast<float>(g_time);
}

float AnimateWith(ImGuiID id, float target, float speed, float dt) {
    float& value = g_animations[id];
    const float factor = 1.0f - std::exp(-speed * dt);
    value += (target - value) * factor;
    if (std::abs(target - value) < 0.0015f) {
        value = target;
    }
    return value;
}

float Animate(ImGuiID id, float target, float speed) {
    return AnimateWith(id, target, speed, g_dt);
}

// -----------------------------------------------------------------------------
// 图标
// -----------------------------------------------------------------------------
void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 center, float size, ImU32 color,
              float thickness) {
    const float half = size * 0.5f;
    const float x = center.x;
    const float y = center.y;
    const float t = std::max(1.1f, thickness);
    const ImU32 col = color;

    auto line = [&](float ax, float ay, float bx, float by) {
        dl->AddLine(ImVec2(x + ax, y + ay), ImVec2(x + bx, y + by), col, t);
    };
    auto rectStroke = [&](float ax, float ay, float bx, float by, float rounding) {
        dl->AddRect(ImVec2(x + ax, y + ay), ImVec2(x + bx, y + by), col, rounding,
                    0, t);
    };

    switch (icon) {
        case Icon::None:
            break;
        case Icon::Monitor: {
            rectStroke(-0.82f * half, -0.62f * half, 0.82f * half, 0.30f * half,
                       half * 0.14f);
            line(-0.30f * half, 0.30f * half, -0.34f * half, 0.52f * half);
            line(0.30f * half, 0.30f * half, 0.34f * half, 0.52f * half);
            line(-0.52f * half, 0.52f * half, 0.52f * half, 0.52f * half);
            break;
        }
        case Icon::Sliders: {
            const float offsets[3] = {-0.55f, 0.0f, 0.55f};
            const float knobs[3] = {0.30f, -0.34f, 0.10f};
            for (int i = 0; i < 3; ++i) {
                const float yy = offsets[i] * half * 0.95f;
                line(-0.8f * half, yy, 0.8f * half, yy);
                dl->AddCircleFilled(ImVec2(x + knobs[i] * half * 1.6f, y + yy),
                                    half * 0.17f, col, 16);
            }
            break;
        }
        case Icon::Power: {
            dl->PathArcTo(ImVec2(x, y + 0.06f * half), half * 0.68f, -2.4f, 2.4f, 28);
            dl->PathStroke(col, 0, t);
            line(0.0f, -0.82f * half, 0.0f, -0.06f * half);
            break;
        }
        case Icon::Refresh: {
            dl->PathArcTo(ImVec2(x, y), half * 0.68f, -0.6f, 4.4f, 32);
            dl->PathStroke(col, 0, t);
            const ImVec2 tip(x + std::cos(4.4f) * half * 0.68f,
                             y + std::sin(4.4f) * half * 0.68f);
            dl->AddLine(tip, ImVec2(tip.x - half * 0.36f, tip.y - half * 0.02f),
                        col, t);
            dl->AddLine(tip, ImVec2(tip.x - half * 0.04f, tip.y - half * 0.34f),
                        col, t);
            break;
        }
        case Icon::ArrowRight: {
            line(-0.62f * half, 0.0f, 0.58f * half, 0.0f);
            line(0.24f * half, -0.34f * half, 0.58f * half, 0.0f);
            line(0.24f * half, 0.34f * half, 0.58f * half, 0.0f);
            break;
        }
        case Icon::ArrowUpRight: {
            line(-0.5f * half, 0.5f * half, 0.5f * half, -0.5f * half);
            line(0.5f * half, -0.5f * half, -0.02f * half, -0.5f * half);
            line(0.5f * half, -0.5f * half, 0.5f * half, 0.02f * half);
            break;
        }
        case Icon::File: {
            dl->PathLineTo(ImVec2(x - 0.52f * half, y - 0.68f * half));
            dl->PathLineTo(ImVec2(x + 0.14f * half, y - 0.68f * half));
            dl->PathLineTo(ImVec2(x + 0.52f * half, y - 0.30f * half));
            dl->PathLineTo(ImVec2(x + 0.52f * half, y + 0.68f * half));
            dl->PathLineTo(ImVec2(x - 0.52f * half, y + 0.68f * half));
            dl->PathStroke(col, ImDrawFlags_Closed, t);
            line(0.12f * half, -0.68f * half, 0.12f * half, -0.28f * half);
            line(0.12f * half, -0.28f * half, 0.52f * half, -0.28f * half);
            break;
        }
        case Icon::Folder: {
            dl->PathLineTo(ImVec2(x - 0.72f * half, y - 0.44f * half));
            dl->PathLineTo(ImVec2(x - 0.20f * half, y - 0.44f * half));
            dl->PathLineTo(ImVec2(x - 0.02f * half, y - 0.22f * half));
            dl->PathLineTo(ImVec2(x + 0.72f * half, y - 0.22f * half));
            dl->PathLineTo(ImVec2(x + 0.72f * half, y + 0.50f * half));
            dl->PathLineTo(ImVec2(x - 0.72f * half, y + 0.50f * half));
            dl->PathStroke(col, ImDrawFlags_Closed, t);
            break;
        }
        case Icon::Close: {
            line(-0.34f * half, -0.34f * half, 0.34f * half, 0.34f * half);
            line(0.34f * half, -0.34f * half, -0.34f * half, 0.34f * half);
            break;
        }
        case Icon::Minimize: {
            line(-0.36f * half, 0.0f, 0.36f * half, 0.0f);
            break;
        }
        case Icon::Check: {
            line(-0.42f * half, 0.02f * half, -0.10f * half, 0.34f * half);
            line(-0.10f * half, 0.34f * half, 0.44f * half, -0.34f * half);
            break;
        }
        case Icon::ChevronDown: {
            line(-0.36f * half, -0.16f * half, 0.0f, 0.22f * half);
            line(0.0f, 0.22f * half, 0.36f * half, -0.16f * half);
            break;
        }
        case Icon::Eye: {
            dl->PathLineTo(ImVec2(x - 0.72f * half, y));
            dl->PathBezierCubicCurveTo(ImVec2(x - 0.30f * half, y - 0.62f * half),
                                       ImVec2(x + 0.30f * half, y - 0.62f * half),
                                       ImVec2(x + 0.72f * half, y));
            dl->PathBezierCubicCurveTo(ImVec2(x + 0.30f * half, y + 0.62f * half),
                                       ImVec2(x - 0.30f * half, y + 0.62f * half),
                                       ImVec2(x - 0.72f * half, y));
            dl->PathStroke(col, 0, t);
            dl->AddCircle(ImVec2(x, y), half * 0.24f, col, 16, t);
            break;
        }
        case Icon::EyeOff: {
            dl->PathLineTo(ImVec2(x - 0.72f * half, y));
            dl->PathBezierCubicCurveTo(ImVec2(x - 0.30f * half, y - 0.56f * half),
                                       ImVec2(x + 0.30f * half, y - 0.56f * half),
                                       ImVec2(x + 0.72f * half, y));
            dl->PathStroke(col, 0, t);
            dl->AddCircle(ImVec2(x, y), half * 0.24f, col, 16, t);
            line(-0.66f * half, 0.52f * half, 0.66f * half, -0.52f * half);
            break;
        }
        case Icon::Shield: {
            dl->PathLineTo(ImVec2(x, y - 0.72f * half));
            dl->PathLineTo(ImVec2(x + 0.58f * half, y - 0.46f * half));
            dl->PathLineTo(ImVec2(x + 0.58f * half, y + 0.10f * half));
            dl->PathBezierCubicCurveTo(ImVec2(x + 0.54f * half, y + 0.46f * half),
                                       ImVec2(x + 0.22f * half, y + 0.66f * half),
                                       ImVec2(x, y + 0.76f * half));
            dl->PathBezierCubicCurveTo(ImVec2(x - 0.22f * half, y + 0.66f * half),
                                       ImVec2(x - 0.54f * half, y + 0.46f * half),
                                       ImVec2(x - 0.58f * half, y + 0.10f * half));
            dl->PathLineTo(ImVec2(x - 0.58f * half, y - 0.46f * half));
            dl->PathStroke(col, ImDrawFlags_Closed, t);
            break;
        }
        case Icon::Server: {
            rectStroke(-0.64f * half, -0.64f * half, 0.64f * half, -0.08f * half,
                       half * 0.12f);
            rectStroke(-0.64f * half, 0.08f * half, 0.64f * half, 0.64f * half,
                       half * 0.12f);
            dl->AddCircleFilled(ImVec2(x - 0.42f * half, y - 0.36f * half),
                                half * 0.07f, col, 8);
            dl->AddCircleFilled(ImVec2(x - 0.42f * half, y + 0.36f * half),
                                half * 0.07f, col, 8);
            break;
        }
        case Icon::User: {
            dl->AddCircle(ImVec2(x, y - 0.34f * half), half * 0.32f, col, 20, t);
            dl->PathArcTo(ImVec2(x, y + 0.74f * half), half * 0.56f, 3.42f, 6.0f, 24);
            dl->PathStroke(col, 0, t);
            break;
        }
        case Icon::Lock: {
            rectStroke(-0.52f * half, -0.08f * half, 0.52f * half, 0.64f * half,
                       half * 0.14f);
            dl->PathArcTo(ImVec2(x, y - 0.10f * half), half * 0.32f, 3.14f, 6.28f, 16);
            dl->PathStroke(col, 0, t);
            break;
        }
        case Icon::Wifi: {
            dl->PathArcTo(ImVec2(x, y + 0.34f * half), half * 0.72f, 3.7f, 5.72f, 24);
            dl->PathStroke(col, 0, t);
            dl->PathArcTo(ImVec2(x, y + 0.34f * half), half * 0.42f, 3.7f, 5.72f, 20);
            dl->PathStroke(col, 0, t);
            dl->AddCircleFilled(ImVec2(x, y + 0.44f * half), half * 0.10f, col, 10);
            break;
        }
        case Icon::Link: {
            line(-0.62f * half, 0.0f, 0.62f * half, 0.0f);
            dl->AddCircle(ImVec2(x - 0.44f * half, y), half * 0.28f, col, 16, t);
            dl->AddCircle(ImVec2(x + 0.44f * half, y), half * 0.28f, col, 16, t);
            break;
        }
        case Icon::Copy: {
            rectStroke(-0.58f * half, -0.44f * half, 0.22f * half, 0.62f * half,
                       half * 0.10f);
            rectStroke(-0.22f * half, -0.62f * half, 0.58f * half, 0.44f * half,
                       half * 0.10f);
            break;
        }
        case Icon::Clock: {
            dl->AddCircle(ImVec2(x, y), half * 0.68f, col, 28, t);
            line(0.0f, -0.34f * half, 0.0f, 0.04f * half);
            line(0.0f, 0.04f * half, 0.28f * half, 0.24f * half);
            break;
        }
        case Icon::Fullscreen: {
            line(-0.62f * half, -0.36f * half, -0.62f * half, -0.62f * half);
            line(-0.62f * half, -0.62f * half, -0.36f * half, -0.62f * half);
            line(0.62f * half, -0.36f * half, 0.62f * half, -0.62f * half);
            line(0.62f * half, -0.62f * half, 0.36f * half, -0.62f * half);
            line(-0.62f * half, 0.36f * half, -0.62f * half, 0.62f * half);
            line(-0.62f * half, 0.62f * half, -0.36f * half, 0.62f * half);
            line(0.62f * half, 0.36f * half, 0.62f * half, 0.62f * half);
            line(0.62f * half, 0.62f * half, 0.36f * half, 0.62f * half);
            break;
        }
        case Icon::Expand: {
            line(-0.58f * half, 0.0f, 0.58f * half, 0.0f);
            line(-0.22f * half, -0.34f * half, -0.58f * half, 0.0f);
            line(-0.22f * half, 0.34f * half, -0.58f * half, 0.0f);
            line(0.22f * half, -0.34f * half, 0.58f * half, 0.0f);
            line(0.22f * half, 0.34f * half, 0.58f * half, 0.0f);
            break;
        }
        case Icon::Grid: {
            rectStroke(-0.62f * half, -0.62f * half, -0.10f * half, -0.10f * half,
                       half * 0.08f);
            rectStroke(0.10f * half, -0.62f * half, 0.62f * half, -0.10f * half,
                       half * 0.08f);
            rectStroke(-0.62f * half, 0.10f * half, -0.10f * half, 0.62f * half,
                       half * 0.08f);
            rectStroke(0.10f * half, 0.10f * half, 0.62f * half, 0.62f * half,
                       half * 0.08f);
            break;
        }
        case Icon::Download: {
            line(0.0f, -0.62f * half, 0.0f, 0.20f * half);
            line(-0.30f * half, -0.10f * half, 0.0f, 0.20f * half);
            line(0.30f * half, -0.10f * half, 0.0f, 0.20f * half);
            line(-0.56f * half, 0.52f * half, 0.56f * half, 0.52f * half);
            break;
        }
        case Icon::Upload: {
            line(0.0f, 0.62f * half, 0.0f, -0.20f * half);
            line(-0.30f * half, 0.10f * half, 0.0f, -0.20f * half);
            line(0.30f * half, 0.10f * half, 0.0f, -0.20f * half);
            line(-0.56f * half, 0.52f * half, 0.56f * half, 0.52f * half);
            break;
        }
        case Icon::Alert: {
            dl->AddCircle(ImVec2(x, y), half * 0.70f, col, 28, t);
            line(0.0f, -0.34f * half, 0.0f, 0.14f * half);
            dl->AddCircleFilled(ImVec2(x, y + 0.36f * half), half * 0.08f, col, 8);
            break;
        }
        case Icon::Info: {
            dl->AddCircle(ImVec2(x, y), half * 0.70f, col, 28, t);
            line(0.0f, -0.06f * half, 0.0f, 0.36f * half);
            dl->AddCircleFilled(ImVec2(x, y - 0.32f * half), half * 0.08f, col, 8);
            break;
        }
        case Icon::Mouse: {
            rectStroke(-0.34f * half, -0.68f * half, 0.34f * half, 0.68f * half,
                       half * 0.34f);
            line(0.0f, -0.68f * half, 0.0f, -0.12f * half);
            break;
        }
        case Icon::Sun: {
            dl->AddCircle(ImVec2(x, y), half * 0.34f, col, 20, t);
            for (int i = 0; i < 8; ++i) {
                const float angle = i * (6.2831853f / 8.0f);
                const float x0 = x + std::cos(angle) * half * 0.56f;
                const float y0 = y + std::sin(angle) * half * 0.56f;
                const float x1 = x + std::cos(angle) * half * 0.80f;
                const float y1 = y + std::sin(angle) * half * 0.80f;
                dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), col, t);
            }
            break;
        }
        case Icon::Moon: {
            dl->AddCircle(ImVec2(x, y), half * 0.62f, col, 28, t);
            dl->PathArcTo(ImVec2(x, y), half * 0.62f, -1.5708f, 1.5708f, 24);
            dl->PathFillConvex(col);
            break;
        }
        case Icon::Maximize: {
            rectStroke(-0.52f * half, -0.52f * half, 0.52f * half, 0.52f * half,
                       half * 0.12f);
            break;
        }
        case Icon::Restore: {
            rectStroke(-0.60f * half, -0.26f * half, 0.26f * half, 0.60f * half,
                       half * 0.12f);
            dl->AddLine(ImVec2(x - 0.26f * half, y + 0.60f * half),
                        ImVec2(x + 0.60f * half, y + 0.60f * half), col, t);
            dl->AddLine(ImVec2(x + 0.60f * half, y + 0.60f * half),
                        ImVec2(x + 0.60f * half, y - 0.26f * half), col, t);
            dl->AddLine(ImVec2(x + 0.60f * half, y - 0.26f * half),
                        ImVec2(x + 0.26f * half, y - 0.26f * half), col, t);
            break;
        }
        case Icon::Dot: {
            dl->AddCircleFilled(ImVec2(x, y), half * 0.34f, col, 14);
            break;
        }
        case Icon::Keyboard: {
            rectStroke(-0.78f * half, -0.42f * half, 0.78f * half, 0.42f * half,
                       half * 0.14f);
            for (int i = 0; i < 4; ++i) {
                const float kx = -0.54f * half + i * 0.36f * half;
                line(kx, -0.14f * half, kx + 0.14f * half, -0.14f * half);
            }
            line(-0.34f * half, 0.14f * half, 0.34f * half, 0.14f * half);
            break;
        }
    }
}

// -----------------------------------------------------------------------------
// 基础绘制
// -----------------------------------------------------------------------------
void Shadow(ImDrawList* drawList, ImVec2 min, ImVec2 max, float rounding,
            float strength, float spread) {
    const Palette& c = Colors();
    const float scale = ContentAlpha() * strength;
    constexpr int kLayers = 7;
    for (int i = kLayers; i >= 1; --i) {
        const float grow = spread * (static_cast<float>(i) / kLayers);
        const float alpha =
            0.028f * scale * (1.0f - static_cast<float>(i) / (kLayers + 1.0f));
        drawList->AddRectFilled(ImVec2(min.x - grow, min.y - grow * 0.45f),
                                ImVec2(max.x + grow, max.y + grow),
                                Alpha(c.shadow, alpha), rounding + grow);
    }
}

void Label(const char* text) {
    const Palette& c = Colors();
    ImGui::PushFont(FontsRef().small);
    ImGui::PushStyleColor(ImGuiCol_Text, Vec4(A(c.textDim)));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void Caption(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    TextV(fmt, args, Colors().textFaint, FontsRef().small);
    va_end(args);
}

void Dim(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    TextV(fmt, args, Colors().textDim, FontsRef().body);
    va_end(args);
}

void Body(const char* text, ImU32 color) {
    ImGui::PushStyleColor(ImGuiCol_Text, Vec4(A(color == 0 ? TextColor() : color)));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

void TitleText(const char* text, float size) {
    ImGui::PushFont(FontsRef().heading);
    ImGui::PushStyleColor(ImGuiCol_Text, Vec4(A(Colors().text)));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    (void)size;
}

bool LinkText(const char* id, const char* label, ImU32 color) {
    const Palette& c = Colors();
    const ImVec2 size(TextWidthOf(FontsRef().body, label), ImGui::GetTextLineHeight());
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered();
    const float hover = Animate(ImGui::GetItemID(), hovered ? 1.0f : 0.0f, 20.0f);
    const ImU32 base = color == 0 ? c.text : color;
    ImGui::PushFont(FontsRef().body);
    ImGui::GetWindowDrawList()->AddText(
        pos, A(Mix(base, c.accent, hover * 0.85f)), label);
    ImGui::PopFont();
    if (hovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    return pressed;
}

void Chip(const char* text, ImU32 background, ImU32 foreground, float height) {
    ImGui::PushFont(FontsRef().small);
    const ImVec2 textSize = ImGui::CalcTextSize(text);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = textSize.x + 18.0f;
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height),
                            A(background), height * 0.5f);
    drawList->AddText(ImVec2(pos.x + 9.0f, pos.y + (height - textSize.y) * 0.5f),
                      A(foreground), text);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(width, height));
}

void StatusDot(ImVec2 center, ImU32 color, bool pulse, float radius) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (pulse) {
        const float phase = std::fmod(Now(), 1.8f) / 1.8f;
        const float ring = radius + 2.0f + phase * 5.0f;
        dl->AddCircleFilled(center, ring, Alpha(color, (1.0f - phase) * 0.22f), 24);
    }
    dl->AddCircleFilled(center, radius, A(color), 16);
}

void Progress(float fraction, ImVec2 size, ImU32 fill) {
    const Palette& c = Colors();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float rounding = size.y * 0.5f;
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), A(c.surfaceMuted),
                      rounding);
    const float filled = std::clamp(fraction, 0.0f, 1.0f) * size.x;
    if (filled > 1.0f) {
        dl->AddRectFilled(pos, ImVec2(pos.x + filled, pos.y + size.y),
                          A(fill == 0 ? c.ink : fill), rounding);
    }
    ImGui::Dummy(size);
}

void CardBackground(ImVec2 min, ImVec2 max, float rounding, bool border,
                    float shadowStrength) {
    const Palette& c = Colors();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (shadowStrength > 0.0f) {
        Shadow(dl, min, max, rounding, shadowStrength);
    }
    dl->AddRectFilled(min, max, A(c.surface), rounding);
    if (border) {
        dl->AddRect(min, max, A(c.hairline), rounding, 0, 1.0f);
    }
}

// -----------------------------------------------------------------------------
// 控件
// -----------------------------------------------------------------------------
bool Button(const char* id, const char* label, ImVec2 size, ButtonStyle style,
            Icon icon, bool enabled) {
    const Palette& c = Colors();
    const ImVec2 labelSize(TextWidthOf(FontsRef().body, label != nullptr ? label : ""),
                           ImGui::GetTextLineHeight());

    const float height = size.y > 0.0f ? size.y : 42.0f;
    const float iconBox = 17.0f;
    const float iconGap = (icon != Icon::None && label != nullptr && *label != '\0')
                              ? 8.0f
                              : 0.0f;
    const float contentWidth =
        labelSize.x + (icon != Icon::None ? iconBox : 0.0f) + iconGap;
    float width = size.x;
    if (width == 0.0f) {
        width = contentWidth + 36.0f;
    } else if (width < 0.0f) {
        // 负数表示相对可用宽度收缩：-1 = 占满一行。
        width = std::max(48.0f, ImGui::GetContentRegionAvail().x + width);
    }

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 max(pos.x + width, pos.y + height);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImGui::EndDisabled();

    const ImGuiID wid = ImGui::GetItemID();
    const float hover = Animate(wid, hovered && enabled ? 1.0f : 0.0f, 20.0f);
    const float press =
        Animate(wid ^ 0x51ed270b, held && enabled ? 1.0f : 0.0f, 34.0f);

    if (hovered && enabled) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if (ImGui::IsItemActivated() && enabled) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        SpawnRipple(wid,
                    ImVec2(std::clamp(mouse.x, pos.x, max.x),
                           std::clamp(mouse.y, pos.y, max.y)),
                    pos, max, height * 0.3f);
    }

    const float inset = press * 1.2f;
    const ImVec2 drawMin(pos.x + inset, pos.y + inset * 0.6f);
    const ImVec2 drawMax(max.x - inset, max.y - inset * 0.6f);
    const float rounding = std::min(height * 0.5f, 13.0f);

    ImU32 background = 0;
    ImU32 border = 0;
    ImU32 textColor = c.text;
    ImU32 rippleColor = c.text;
    switch (style) {
        case ButtonStyle::Primary:
            background = Mix(c.ink, c.inkHover, hover * 0.85f + press * 0.15f);
            textColor = c.onInk;
            rippleColor = c.onInk;
            Shadow(dl, drawMin, drawMax, rounding, 0.55f + hover * 0.35f, 9.0f);
            break;
        case ButtonStyle::Secondary:
            background = Mix(c.surface, c.surfaceMuted, hover);
            border = Mix(c.hairline, c.hairlineStrong, hover);
            rippleColor = c.text;
            break;
        case ButtonStyle::Ghost:
            background = Mix(0, c.surfaceMuted, hover * 0.9f);
            rippleColor = c.text;
            break;
        case ButtonStyle::Quiet:
            background = Mix(0, c.surfaceMuted, hover);
            textColor = Mix(c.textDim, c.text, hover);
            rippleColor = c.text;
            break;
        case ButtonStyle::Danger:
            background = Mix(0, c.dangerSoft, hover);
            textColor = c.danger;
            rippleColor = c.danger;
            break;
    }

    if (alphaOf(background) != 0) {
        dl->AddRectFilled(drawMin, drawMax, A(background), rounding);
    }
    DrawRipples(dl, wid, drawMin, drawMax, rounding, rippleColor);
    if (border != 0) {
        dl->AddRect(drawMin, drawMax, A(border), rounding, 0, 1.0f);
    }

    const float contentX = drawMin.x + (width - contentWidth) * 0.5f;
    const float centerY = (drawMin.y + drawMax.y) * 0.5f;
    float cursorX = contentX;
    if (icon != Icon::None) {
        DrawIcon(dl, icon, ImVec2(cursorX + iconBox * 0.5f, centerY), iconBox,
                 A(textColor), 1.7f);
        cursorX += iconBox + iconGap;
    }
    if (label != nullptr && *label != '\0') {
        ImGui::PushFont(FontsRef().body);
        dl->AddText(ImVec2(cursorX, centerY - labelSize.y * 0.5f), A(textColor),
                    label);
        ImGui::PopFont();
    }
    if (!enabled) {
        dl->AddRectFilled(drawMin, drawMax, Alpha(c.surface, 0.45f), rounding);
    }
    return pressed && enabled;
}

bool IconButton(const char* id, Icon icon, float box, const char* tooltip,
                bool active, ButtonStyle style, bool enabled) {
    const Palette& c = Colors();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(box, box));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImGui::EndDisabled();

    const ImGuiID wid = ImGui::GetItemID();
    const float hover = Animate(wid, hovered && enabled ? 1.0f : 0.0f, 22.0f);

    if (hovered && enabled) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if (ImGui::IsItemActivated() && enabled) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        SpawnRipple(wid, mouse, pos, ImVec2(pos.x + box, pos.y + box), box * 0.5f);
    }

    ImU32 background = 0;
    ImU32 iconColor = c.textDim;
    switch (style) {
        case ButtonStyle::Primary:
            background = Mix(c.ink, c.inkHover, hover);
            iconColor = c.onInk;
            break;
        case ButtonStyle::Quiet:
            background = Mix(0, c.surfaceMuted, hover);
            iconColor = Mix(c.textFaint, c.text, hover);
            break;
        default:
            background = Mix(0, c.surfaceMuted, hover);
            iconColor = Mix(c.textDim, c.text, hover);
            break;
    }
    if (active) {
        background = c.surfaceMuted;
        iconColor = c.text;
    }
    const float rounding = box * 0.34f;
    if (alphaOf(background) != 0) {
        dl->AddRectFilled(pos, ImVec2(pos.x + box, pos.y + box), A(background),
                          rounding);
    }
    DrawRipples(dl, wid, pos, ImVec2(pos.x + box, pos.y + box), rounding, iconColor);
    DrawIcon(dl, icon, ImVec2(pos.x + box * 0.5f, pos.y + box * 0.5f), box * 0.5f,
             A(iconColor), 1.6f);
    if (hovered && tooltip != nullptr) {
        ImGui::SetTooltip("%s", tooltip);
    }
    (void)held;
    return pressed && enabled;
}

bool InputField(const char* id, const char* label, std::string& value, bool password,
                ImGuiInputTextFlags flags, float width) {
    const Palette& c = Colors();
    if (label != nullptr && *label != '\0') {
        Label(label);
        ImGui::Dummy(ImVec2(0.0f, 1.0f));
    }
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Vec4(A(c.surfaceMuted)));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, Vec4(A(c.surfaceMuted)));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, Vec4(A(c.surfaceMuted)));
    ImGui::PushStyleColor(ImGuiCol_Border, Vec4(A(c.hairline)));
    ImGui::PushStyleColor(ImGuiCol_Text, Vec4(A(c.text)));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14.0f, 12.0f));

    char buffer[1024]{};
    std::strncpy(buffer, value.c_str(), sizeof(buffer) - 1);
    if (password) {
        flags |= ImGuiInputTextFlags_Password;
    }
    ImGui::SetNextItemWidth(width);
    const bool changed = ImGui::InputText(id, buffer, sizeof(buffer), flags);
    if (changed) {
        value = buffer;
    }
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool focused = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    if (focused || hovered) {
        if (focused) {
            dl->AddRect(ImVec2(min.x - 3.0f, min.y - 3.0f),
                        ImVec2(max.x + 3.0f, max.y + 3.0f),
                        A(Alpha(c.accent, 0.14f)), 14.0f, 0, 3.0f);
        }
        dl->AddRect(min, max, A(focused ? c.accent : c.hairlineStrong), 12.0f, 0,
                    focused ? 1.6f : 1.0f);
    }
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(5);
    return changed;
}

bool IntField(const char* id, const char* label, int& value, int minimum,
              int maximum, float width) {
    const Palette& c = Colors();
    if (label != nullptr && *label != '\0') {
        Label(label);
        ImGui::Dummy(ImVec2(0.0f, 1.0f));
    }
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Vec4(A(c.surfaceMuted)));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, Vec4(A(c.surfaceMuted)));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, Vec4(A(c.surfaceMuted)));
    ImGui::PushStyleColor(ImGuiCol_Border, Vec4(A(c.hairline)));
    ImGui::PushStyleColor(ImGuiCol_Text, Vec4(A(c.text)));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14.0f, 12.0f));
    int temp = value;
    ImGui::SetNextItemWidth(width);
    const bool changed = ImGui::InputInt(id, &temp, 0, 0);
    if (changed) {
        value = std::clamp(temp, minimum, maximum);
    }
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool focused = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    if (focused || hovered) {
        if (focused) {
            dl->AddRect(ImVec2(min.x - 3.0f, min.y - 3.0f),
                        ImVec2(max.x + 3.0f, max.y + 3.0f),
                        A(Alpha(c.accent, 0.14f)), 14.0f, 0, 3.0f);
        }
        dl->AddRect(min, max, A(focused ? c.accent : c.hairlineStrong), 12.0f, 0,
                    focused ? 1.6f : 1.0f);
    }
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(5);
    return changed;
}

bool PasswordField(const char* id, const char* label, std::string& value,
                   bool& reveal) {
    if (label != nullptr && *label != '\0') {
        Label(label);
        ImGui::Dummy(ImVec2(0.0f, 1.0f));
    }
    const float fullWidth = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(fullWidth - 50.0f);
    const bool changed = InputField(id, nullptr, value, !reveal);
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 5.0f);
    if (IconButton(reveal ? "##hide" : "##show", reveal ? Icon::EyeOff : Icon::Eye,
                   34.0f, reveal ? "隐藏密码" : "显示密码", reveal,
                   ButtonStyle::Quiet)) {
        reveal = !reveal;
    }
    return changed;
}

bool Toggle(const char* id, const char* label, bool& value) {
    const Palette& c = Colors();
    const ImVec2 labelSize(
        TextWidthOf(FontsRef().body, label != nullptr ? label : ""),
        ImGui::GetTextLineHeight());

    constexpr float kTrackWidth = 40.0f;
    constexpr float kTrackHeight = 23.0f;
    const float width =
        kTrackWidth + ((label != nullptr && *label != '\0') ? 10.0f + labelSize.x
                                                           : 0.0f);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(width, kTrackHeight));
    const bool hovered = ImGui::IsItemHovered();
    const ImGuiID wid = ImGui::GetItemID();
    const float hover = Animate(wid, hovered ? 1.0f : 0.0f, 22.0f);
    const float on = Animate(wid ^ 0x77aa, value ? 1.0f : 0.0f, 20.0f);
    if (hovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if (ImGui::IsItemActivated()) {
        SpawnRipple(wid, ImGui::GetIO().MousePos, pos,
                    ImVec2(pos.x + kTrackWidth, pos.y + kTrackHeight),
                    kTrackHeight * 0.5f);
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pos, ImVec2(pos.x + kTrackWidth, pos.y + kTrackHeight),
                      A(Mix(c.hairlineStrong, c.accent, on)), kTrackHeight * 0.5f);
    DrawRipples(dl, wid, pos, ImVec2(pos.x + kTrackWidth, pos.y + kTrackHeight),
                kTrackHeight * 0.5f, c.onInk);
    const float knob = kTrackHeight - 6.0f;
    const float knobX = Lerp(pos.x + 3.0f, pos.x + kTrackWidth - knob - 3.0f, on);
    const ImVec2 knobCenter(knobX + knob * 0.5f, pos.y + kTrackHeight * 0.5f);
    dl->AddCircleFilled(knobCenter, knob * 0.5f, A(c.surface), 24);
    dl->AddCircle(knobCenter, knob * 0.5f, A(Alpha(c.shadow, 0.10f + hover * 0.08f)),
                  24, 1.0f);
    if (label != nullptr && *label != '\0') {
        ImGui::PushFont(FontsRef().body);
        dl->AddText(ImVec2(pos.x + kTrackWidth + 10.0f,
                           pos.y + (kTrackHeight - labelSize.y) * 0.5f),
                    A(Mix(c.textDim, c.text, hover)), label);
        ImGui::PopFont();
    }
    if (pressed) {
        value = !value;
    }
    return pressed;
}

bool SliderFloatField(const char* id, const char* label, float& value, float minimum,
                      float maximum, const char* format) {
    const Palette& c = Colors();
    char valueText[64]{};
    std::snprintf(valueText, sizeof(valueText), format, static_cast<double>(value));

    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 rowPos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushFont(FontsRef().small);
    const ImVec2 labelSize = ImGui::CalcTextSize(label != nullptr ? label : "");
    dl->AddText(rowPos, A(c.textDim), label != nullptr ? label : "");
    ImGui::PopFont();
    ImGui::PushFont(FontsRef().body);
    const ImVec2 valueSize = ImGui::CalcTextSize(valueText);
    dl->AddText(ImVec2(rowPos.x + width - valueSize.x, rowPos.y - 2.0f),
                A(c.text), valueText);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(width, 20.0f));

    const float height = 26.0f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(width, height));
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    const ImGuiID wid = ImGui::GetItemID();
    const float hover = Animate(wid, (hovered || active) ? 1.0f : 0.0f, 22.0f);

    const float trackLeft = pos.x + 7.0f;
    const float trackRight = pos.x + width - 7.0f;
    bool changed = false;
    if (active && trackRight > trackLeft) {
        const float fraction = std::clamp(
            (ImGui::GetIO().MousePos.x - trackLeft) / (trackRight - trackLeft), 0.0f,
            1.0f);
        const float next = minimum + fraction * (maximum - minimum);
        if (std::abs(next - value) > 1e-4f) {
            value = next;
            changed = true;
        }
    }
    const float fraction = std::clamp(
        (value - minimum) / std::max(1e-5f, maximum - minimum), 0.0f, 1.0f);
    const float centerY = pos.y + height * 0.5f;
    const float knobX = Lerp(trackLeft, trackRight, fraction);
    dl->AddRectFilled(ImVec2(trackLeft, centerY - 3.0f),
                      ImVec2(trackRight, centerY + 3.0f), A(c.surfaceMuted), 3.0f);
    dl->AddRectFilled(ImVec2(trackLeft, centerY - 3.0f), ImVec2(knobX, centerY + 3.0f),
                      A(c.ink), 3.0f);
    const float knobRadius = 8.0f + hover * 1.5f;
    Shadow(dl, ImVec2(knobX - knobRadius, centerY - knobRadius),
           ImVec2(knobX + knobRadius, centerY + knobRadius), knobRadius, 0.5f, 4.0f);
    dl->AddCircleFilled(ImVec2(knobX, centerY), knobRadius, A(c.surface), 32);
    dl->AddCircle(ImVec2(knobX, centerY), knobRadius, A(c.hairlineStrong), 32, 1.0f);
    if (hover > 0.02f) {
        dl->AddCircle(ImVec2(knobX, centerY), knobRadius + 4.0f,
                      A(Alpha(c.accent, hover * 0.20f)), 32, 1.0f);
    }
    if (hovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }
    return changed;
}

bool SliderIntField(const char* id, const char* label, int& value, int minimum,
                    int maximum) {
    float temp = static_cast<float>(value);
    const bool changed = SliderFloatField(id, label, temp, static_cast<float>(minimum),
                                          static_cast<float>(maximum), "%.0f");
    if (changed) {
        value = std::clamp(static_cast<int>(std::lround(temp)), minimum, maximum);
    }
    return changed;
}

bool Segmented(const char* id, int& index, const char* const* items, int count,
               float width, float height) {
    if (count <= 0) {
        return false;
    }
    const Palette& c = Colors();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::InvisibleButton(id, ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    const ImGuiID wid = ImGui::GetItemID();
    const float padding = 3.0f;
    const float segmentWidth = (width - padding * 2.0f) / static_cast<float>(count);
    const float rounding = height * 0.34f;

    dl->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), A(c.surfaceMuted),
                      rounding);
    const float selected = Animate(wid ^ 0x1d3c, static_cast<float>(index), 24.0f);
    const ImVec2 pillMin(pos.x + padding + selected * segmentWidth, pos.y + padding);
    const ImVec2 pillMax(pillMin.x + segmentWidth, pos.y + height - padding);
    Shadow(dl, pillMin, pillMax, rounding * 0.8f, 0.55f, 4.0f);
    dl->AddRectFilled(pillMin, pillMax, A(c.surface), rounding * 0.8f);

    ImGui::PushFont(FontsRef().body);
    for (int i = 0; i < count; ++i) {
        const ImVec2 textSize = ImGui::CalcTextSize(items[i]);
        const float textX = pos.x + padding + segmentWidth * (i + 0.5f) - textSize.x * 0.5f;
        const float distance = std::abs(selected - static_cast<float>(i));
        const ImU32 color = Mix(c.textDim, c.text, std::clamp(1.0f - distance, 0.0f, 1.0f));
        dl->AddText(ImVec2(textX, pos.y + (height - textSize.y) * 0.5f), A(color),
                    items[i]);
    }
    ImGui::PopFont();

    if (hovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        const float x = ImGui::GetIO().MousePos.x - pos.x - padding;
        const int next = std::clamp(static_cast<int>(x / segmentWidth), 0, count - 1);
        if (next != index) {
            index = next;
            return true;
        }
    }
    return false;
}

void SectionTitle(const char* title, const char* subtitle) {
    ImGui::PushFont(FontsRef().bodyStrong);
    ImGui::PushStyleColor(ImGuiCol_Text, Vec4(A(Colors().text)));
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    if (subtitle != nullptr && *subtitle != '\0') {
        ImGui::PushFont(FontsRef().small);
        ImGui::PushStyleColor(ImGuiCol_Text, Vec4(A(Colors().textFaint)));
        ImGui::TextUnformatted(subtitle);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }
}

}  // namespace ra::client::ui
