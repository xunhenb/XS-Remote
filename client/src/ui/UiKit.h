#pragma once

#include <string>

#include <imgui.h>

#include "ui/UiTheme.h"

namespace ra::client::ui {

// -----------------------------------------------------------------------------
// 动效
// -----------------------------------------------------------------------------
float EaseOutCubic(float t);
float EaseOutQuint(float t);
float EaseOutExpo(float t);
float EaseInOutCubic(float t);
float EaseOutBack(float t);
float Lerp(float a, float b, float t);

void BeginFrame();
float Dt();
float Now();

// 指数趋近：与帧率无关，speed 越大越快（约 speed 次/秒的收敛速度）。
float Animate(ImGuiID id, float target, float speed = 18.0f);
float AnimateWith(ImGuiID id, float target, float speed, float dt);

// -----------------------------------------------------------------------------
// 图标：全部用矢量路径绘制，不依赖额外字体。
// -----------------------------------------------------------------------------
enum class Icon : int {
    None,
    Monitor,
    Sliders,
    Power,
    Refresh,
    ArrowRight,
    ArrowUpRight,
    File,
    Folder,
    Close,
    Minimize,
    Check,
    ChevronDown,
    Eye,
    EyeOff,
    Shield,
    Server,
    User,
    Lock,
    Wifi,
    Link,
    Copy,
    Clock,
    Fullscreen,
    Grid,
    Download,
    Upload,
    Alert,
    Info,
    Mouse,
    Keyboard,
    Expand,
    Sun,
    Moon,
    Dot,
    Maximize,
    Restore,
};

void DrawIcon(ImDrawList* drawList, Icon icon, ImVec2 center, float size,
              ImU32 color, float thickness = 1.6f);

// -----------------------------------------------------------------------------
// 基础绘制
// -----------------------------------------------------------------------------
void Shadow(ImDrawList* drawList, ImVec2 min, ImVec2 max, float rounding,
            float strength = 1.0f, float spread = 16.0f);

void Label(const char* text);
void Caption(const char* fmt, ...);
void Dim(const char* fmt, ...);
void Body(const char* text, ImU32 color = 0);
void TitleText(const char* text, float size = 26.0f);
bool LinkText(const char* id, const char* label, ImU32 color = 0);
void Chip(const char* text, ImU32 background, ImU32 foreground,
          float height = 24.0f);
void StatusDot(ImVec2 center, ImU32 color, bool pulse = false,
               float radius = 3.5f);
void Progress(float fraction, ImVec2 size, ImU32 fill = 0);

// 卡片底板（内容由调用方在 min + padding 处自己排）
void CardBackground(ImVec2 min, ImVec2 max, float rounding = 20.0f,
                    bool border = true, float shadowStrength = 1.0f);

// -----------------------------------------------------------------------------
// 控件
// -----------------------------------------------------------------------------
enum class ButtonStyle { Primary, Secondary, Ghost, Quiet, Danger };

bool Button(const char* id, const char* label, ImVec2 size = ImVec2(0, 0),
            ButtonStyle style = ButtonStyle::Secondary, Icon icon = Icon::None,
            bool enabled = true);
bool IconButton(const char* id, Icon icon, float box = 36.0f,
                const char* tooltip = nullptr, bool active = false,
                ButtonStyle style = ButtonStyle::Ghost, bool enabled = true);

bool InputField(const char* id, const char* label, std::string& value,
                bool password = false, ImGuiInputTextFlags flags = 0,
                float width = -FLT_MIN);
bool IntField(const char* id, const char* label, int& value, int minimum,
              int maximum, float width = -FLT_MIN);
bool PasswordField(const char* id, const char* label, std::string& value,
                   bool& reveal);
bool Toggle(const char* id, const char* label, bool& value);
bool SliderFloatField(const char* id, const char* label, float& value,
                      float minimum, float maximum, const char* format = "%.0f");
bool SliderIntField(const char* id, const char* label, int& value, int minimum,
                    int maximum);
bool Segmented(const char* id, int& index, const char* const* items, int count,
               float width, float height = 36.0f);

// 段落标题（设置页右侧用）
void SectionTitle(const char* title, const char* subtitle = nullptr);

}  // namespace ra::client::ui
