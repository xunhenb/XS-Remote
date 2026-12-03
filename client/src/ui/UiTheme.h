#pragma once

#include <cstdint>

#include <imgui.h>

namespace ra::client::ui {

// -----------------------------------------------------------------------------
// 设计令牌：一套颜色同时描述浅色（纯白）与深色主题。
// 所有 UI 代码只从这里取色，不再出现散落的 IM_COL32。
// -----------------------------------------------------------------------------
struct Palette {
    ImU32 canvas;         // 窗口底色
    ImU32 surface;        // 卡片
    ImU32 surfaceMuted;   // 输入框 / 胶囊 / 次级底
    ImU32 surfaceHover;
    ImU32 hairline;       // 1px 分隔线
    ImU32 hairlineStrong;
    ImU32 text;
    ImU32 textDim;
    ImU32 textFaint;
    ImU32 ink;            // 主按钮底色
    ImU32 inkHover;
    ImU32 onInk;
    ImU32 accent;
    ImU32 accentSoft;
    ImU32 success;
    ImU32 successSoft;
    ImU32 warning;
    ImU32 warningSoft;
    ImU32 danger;
    ImU32 dangerSoft;
    ImU32 overlay;        // 模态遮罩
    ImU32 shadow;         // 阴影基色
    bool dark = false;
};

struct Fonts {
    ImFont* small = nullptr;       // 13  辅助说明
    ImFont* body = nullptr;        // 16  正文
    ImFont* bodyStrong = nullptr;  // 16  粗体标签
    ImFont* heading = nullptr;     // 26  页面标题
    ImFont* display = nullptr;     // 40  品牌字
};

void LoadFonts();
void ApplyTheme(bool dark, std::uint32_t accentColor);
void RefreshTheme(bool dark, std::uint32_t accentColor);

const Palette& Colors();
const Fonts& FontsRef();

// 颜色工具（ImU32 为 ImGui 的 ABGR 打包格式）
ImU32 Rgba(int r, int g, int b, int a = 255);
ImU32 Alpha(ImU32 color, float alpha);
ImU32 Mix(ImU32 from, ImU32 to, float t);
ImVec4 Vec4(ImU32 color, float alphaScale = 1.0f);

// 全局内容透明度：页面切换时统一淡入淡出（自定义绘制 + ImGui 文本都跟随）
void PushContentAlpha(float alpha);
void PopContentAlpha();
float ContentAlpha();
ImU32 A(ImU32 color);

}  // namespace ra::client::ui
