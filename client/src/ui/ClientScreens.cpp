#include "ra/client/ClientApp.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

#include <Windows.h>
#include <imgui.h>
#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include "VideoTexture.h"
#include "files/FileTransferService.h"
#include "session/RemoteSession.h"
#include "ui/BackgroundRenderer.h"
#include "ui/UiKit.h"
#include "ui/UiTheme.h"

namespace ra::client {
namespace {

using ui::ButtonStyle;
using ui::Icon;

constexpr float kChromeHeight = 52.0f;
constexpr float kPi = 3.14159265358979323846f;

// 品牌标记：墨色圆角方块 + 屏幕图标 + 一枚强调色小点。
void DrawMark(ImDrawList* dl, ImVec2 pos, float size) {
    const auto& c = ui::Colors();
    dl->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size),
                      ui::A(c.ink), size * 0.30f);
    ui::DrawIcon(dl, Icon::Monitor,
                 ImVec2(pos.x + size * 0.5f, pos.y + size * 0.5f), size * 0.46f,
                 ui::A(c.onInk), std::max(1.4f, size * 0.042f));
    dl->AddCircleFilled(ImVec2(pos.x + size - size * 0.16f, pos.y + size * 0.16f),
                        size * 0.09f, ui::A(c.accent), 14);
}

// 圆角状态胶囊：小圆点 + 文案。
void StatusPill(ImDrawList* dl, ImVec2 pos, const char* text, ImU32 fg, ImU32 bg,
                bool pulse, float alpha = 1.0f) {
    ImGui::PushFont(ui::FontsRef().small);
    const ImVec2 textSize = ImGui::CalcTextSize(text);
    const float height = 24.0f;
    const float width = textSize.x + 30.0f;
    dl->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height),
                      ui::A(ui::Alpha(bg, alpha)), height * 0.5f);
    const ImVec2 dot(pos.x + 12.0f, pos.y + height * 0.5f);
    if (pulse) {
        const float phase = std::fmod(ui::Now(), 1.9f) / 1.9f;
        dl->AddCircleFilled(dot, 3.2f + phase * 5.0f,
                            ui::Alpha(fg, (1.0f - phase) * 0.20f * alpha), 20);
    }
    dl->AddCircleFilled(dot, 3.2f, ui::A(ui::Alpha(fg, alpha)), 14);
    dl->AddText(ImVec2(pos.x + 21.0f, pos.y + (height - textSize.y) * 0.5f),
                ui::A(ui::Alpha(fg, alpha)), text);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(width, height));
}

// 设备头像块。
void DeviceAvatar(ImDrawList* dl, ImVec2 min, float size, bool online) {
    const auto& c = ui::Colors();
    dl->AddRectFilled(min, ImVec2(min.x + size, min.y + size),
                      ui::A(online ? c.accentSoft : c.surfaceMuted), size * 0.30f);
    ui::DrawIcon(dl, Icon::Monitor,
                 ImVec2(min.x + size * 0.5f, min.y + size * 0.5f), size * 0.46f,
                 ui::A(online ? c.accent : c.textFaint), 1.7f);
}

std::string firstGlyph(const std::string& text) {
    if (text.empty()) {
        return "?";
    }
    const unsigned char lead = static_cast<unsigned char>(text[0]);
    std::size_t length = 1;
    if ((lead & 0xF0) == 0xE0) {
        length = 3;
    } else if ((lead & 0xE0) == 0xC0) {
        length = 2;
    } else if ((lead & 0xF8) == 0xF0) {
        length = 4;
    }
    return text.substr(0, std::min(length, text.size()));
}

// 工具栏上的紧凑滑杆（高度 26，不需要额外占一行）。
bool CompactSlider(const char* id, const char* label, int& value, int minimum,
                   int maximum, float width) {
    const auto& c = ui::Colors();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushFont(ui::FontsRef().small);
    const ImVec2 labelSize = ImGui::CalcTextSize(label);
    ImGui::PopFont();
    ImGui::PushID(id);
    ImGui::InvisibleButton("##track", ImVec2(width, 26.0f));
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();

    const float trackLeft = pos.x + labelSize.x + 10.0f;
    const float trackRight = pos.x + width - 6.0f;
    bool changed = false;
    if (active) {
        const float fraction = std::clamp(
            (ImGui::GetIO().MousePos.x - trackLeft) / std::max(1.0f, trackRight - trackLeft),
            0.0f, 1.0f);
        const int next = static_cast<int>(
            std::lround(minimum + fraction * (maximum - minimum)));
        if (next != value) {
            value = next;
            changed = true;
        }
    }
    const float fraction = std::clamp(
        static_cast<float>(value - minimum) / std::max(1, maximum - minimum), 0.0f, 1.0f);
    const float centerY = pos.y + 13.0f;
    const float knobX = ui::Lerp(trackLeft, trackRight, fraction);
    dl->AddText(ImVec2(pos.x, centerY - labelSize.y * 0.5f), ui::A(c.textDim), label);
    dl->AddRectFilled(ImVec2(trackLeft, centerY - 2.5f),
                      ImVec2(trackRight, centerY + 2.5f), ui::A(c.surfaceMuted), 3.0f);
    dl->AddRectFilled(ImVec2(trackLeft, centerY - 2.5f), ImVec2(knobX, centerY + 2.5f),
                      ui::A(c.ink), 3.0f);
    const float radius = 6.5f + (hovered || active ? 1.0f : 0.0f);
    dl->AddCircleFilled(ImVec2(knobX, centerY), radius, ui::A(c.surface), 24);
    dl->AddCircle(ImVec2(knobX, centerY), radius, ui::A(c.hairlineStrong), 24, 1.0f);
    if (hovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    return changed;
}

void HairlineY(ImDrawList* dl, float x0, float x1, float y) {
    dl->AddLine(ImVec2(x0, y + 0.5f), ImVec2(x1, y + 0.5f), ui::A(ui::Colors().hairline),
                1.0f);
}

}  // namespace

// -----------------------------------------------------------------------------
// 主绘制入口
// -----------------------------------------------------------------------------
void ClientApp::drawUi() {
    ui::BeginFrame();
    const float dt = ui::Dt();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 workMin = viewport->WorkPos;
    const ImVec2 workMax(viewport->WorkPos.x + viewport->WorkSize.x,
                         viewport->WorkPos.y + viewport->WorkSize.y);
    ImDrawList* background = ImGui::GetBackgroundDrawList();
    const auto& palette = ui::Colors();

    background->AddRectFilled(workMin, workMax, palette.canvas);
    if (m_background && m_background->valid() && m_config.useBackground) {
        background->AddImage(m_background->textureId(), workMin, workMax);
        const int alpha = static_cast<int>(
            std::clamp(m_config.overlayOpacity, 0.0f, 1.0f) * 255.0f);
        background->AddRectFilled(
            workMin, workMax,
            palette.dark ? IM_COL32(6, 7, 10, alpha) : IM_COL32(255, 255, 255, alpha));
    }

    // 屏幕切换：淡入 + 轻微上浮。
    const int screenId = m_loggedIn ? 1 : 0;
    if (screenId != m_uiScreenId) {
        m_uiScreenId = screenId;
        m_uiScreenT = 0.0f;
    }
    m_uiScreenT = std::min(1.0f, m_uiScreenT + dt / 0.42f);
    const float fade = ui::EaseOutCubic(m_uiScreenT);

    ui::PushContentAlpha(fade);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, fade);
    if (m_loggedIn) {
        if (!m_sessionActive) {
            drawDeviceScreen();
        }
    } else {
        drawLoginScreen();
    }
    ImGui::PopStyleVar();
    ui::PopContentAlpha();

    drawDialogLayer();
    if (m_sessionActive) {
        drawSessionOverlay();
    }
    if (m_fileService) {
        const auto progress = m_fileService->progress();
        if (progress.active) {
            m_showFileTransfer = true;
        }
    }
    drawFileTransferWindow();
    drawWindowChrome();
}

// -----------------------------------------------------------------------------
// 无边框标题栏
// -----------------------------------------------------------------------------
void ClientApp::drawWindowChrome() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const auto& c = ui::Colors();
    ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, kChromeHeight), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##WindowChrome", nullptr, flags)) {
        const float width = ImGui::GetWindowWidth();
        const ImVec2 origin = ImGui::GetWindowPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        HairlineY(dl, origin.x, origin.x + width, origin.y + kChromeHeight - 1.0f);

        DrawMark(dl, ImVec2(origin.x + 20.0f, origin.y + (kChromeHeight - 26.0f) * 0.5f),
                 26.0f);
        ImGui::PushFont(ui::FontsRef().bodyStrong);
        dl->AddText(ImVec2(origin.x + 56.0f,
                           origin.y + (kChromeHeight - ImGui::GetFontSize()) * 0.5f),
                    ui::A(m_loggedIn ? c.text : c.textDim), "XS Remote");
        ImGui::PopFont();
        if (m_sessionActive) {
            const float textWidth = 0.0f;
            (void)textWidth;
            dl->AddCircleFilled(ImVec2(origin.x + 152.0f, origin.y + kChromeHeight * 0.5f),
                                3.4f, ui::A(m_sessionControlled ? c.warning : c.success),
                                14);
            ImGui::PushFont(ui::FontsRef().small);
            dl->AddText(ImVec2(origin.x + 162.0f,
                               origin.y + (kChromeHeight - ImGui::GetFontSize()) * 0.5f),
                        ui::A(c.textDim), m_sessionControlled ? "被控会话" : "远程会话");
            ImGui::PopFont();
        }

        // 拖动区域：按下拖动才移动窗口，双击在最大化/还原之间切换。
        const float buttonBox = 34.0f;
        const float closeX = width - 16.0f - buttonBox;
        const float minX = closeX - buttonBox - 6.0f;
        const float maxX = minX - buttonBox - 6.0f;
        const float themeX = maxX - buttonBox - 6.0f;
        const float logoutX = themeX - buttonBox - 6.0f;
        const float settingsX = logoutX - buttonBox - 6.0f;
        const float dragWidth = std::max(80.0f, settingsX - 8.0f);

        ImGui::SetCursorPos(ImVec2(0, 0));
        ImGui::InvisibleButton("##drag", ImVec2(dragWidth, kChromeHeight));
        {
            static bool dragPending = false;
            static ImVec2 pressPos{};
            const bool hovered = ImGui::IsItemHovered();
            if (ImGui::IsItemActivated()) {
                dragPending = true;
                pressPos = ImGui::GetIO().MousePos;
            }
            if (dragPending && ImGui::IsItemActive()) {
                const ImVec2 delta(ImGui::GetIO().MousePos.x - pressPos.x,
                                   ImGui::GetIO().MousePos.y - pressPos.y);
                if (std::abs(delta.x) + std::abs(delta.y) > 5.0f) {
                    dragPending = false;
                    m_window.startDrag();
                }
            }
            if (ImGui::IsItemDeactivated()) {
                dragPending = false;
            }
            if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                dragPending = false;
                m_window.toggleMaximize();
            }
        }

        if (m_loggedIn) {
            ImGui::SetCursorPos(ImVec2(settingsX, (kChromeHeight - buttonBox) * 0.5f));
            if (ui::IconButton("##settings", Icon::Sliders, buttonBox, "设置", m_showSettings,
                               ButtonStyle::Ghost)) {
                m_showSettings = !m_showSettings;
                m_settingsOpen = 0.0f;
            }
            ImGui::SetCursorPos(ImVec2(logoutX, (kChromeHeight - buttonBox) * 0.5f));
            if (ui::IconButton("##logout", Icon::Power, buttonBox, "退出登录", false,
                               ButtonStyle::Ghost)) {
                logout();
            }
        }
        ImGui::SetCursorPos(ImVec2(themeX, (kChromeHeight - buttonBox) * 0.5f));
        if (ui::IconButton("##theme", m_config.theme == "light" ? Icon::Moon : Icon::Sun,
                           buttonBox, m_config.theme == "light" ? "切换到深色" : "切换到浅色",
                           false, ButtonStyle::Ghost)) {
            m_config.theme = m_config.theme == "light" ? "dark" : "light";
            ui::ApplyTheme(m_config.theme != "light", m_config.accentColor);
            (void)common::saveClientConfig(m_configPath, m_config);
        }
        ImGui::SetCursorPos(ImVec2(maxX, (kChromeHeight - buttonBox) * 0.5f));
        if (ui::IconButton("##maximize", m_window.maximized() ? Icon::Restore : Icon::Maximize,
                           buttonBox, m_window.maximized() ? "还原" : "最大化", false,
                           ButtonStyle::Ghost)) {
            m_window.toggleMaximize();
        }
        ImGui::SetCursorPos(ImVec2(minX, (kChromeHeight - buttonBox) * 0.5f));
        if (ui::IconButton("##minimize", Icon::Minimize, buttonBox, "最小化", false,
                           ButtonStyle::Ghost)) {
            if (m_config.minimizeToTray) {
                m_window.hideToTray();
            } else {
                m_window.minimize();
            }
        }
        ImGui::SetCursorPos(ImVec2(closeX, (kChromeHeight - buttonBox) * 0.5f));
        if (ui::IconButton("##close", Icon::Close, buttonBox, "关闭", false,
                           ButtonStyle::Ghost)) {
            m_window.requestClose();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// -----------------------------------------------------------------------------
// 登录 / 注册
// -----------------------------------------------------------------------------
void ClientApp::drawLoginScreen() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const auto& c = ui::Colors();
    const float cardWidth = 424.0f;
    const float margin = 26.0f;
    const float windowWidth = cardWidth + margin * 2.0f;
    const float fade = ui::EaseOutCubic(m_uiScreenT);
    const float offsetY = (1.0f - fade) * 20.0f;

    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
               viewport->WorkPos.y + kChromeHeight +
                   (viewport->WorkSize.y - kChromeHeight) * 0.5f + offsetY),
        ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(windowWidth, 0.0f), ImGuiCond_Always);
    // 小窗口（最小 900x600）里表单放不下时允许滚动，而不是把底部按钮挤出屏幕。
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(windowWidth, 0.0f),
        ImVec2(windowWidth, viewport->WorkSize.y - kChromeHeight - 24.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(margin + 34.0f, margin + 32.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 10.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##Login", nullptr, flags)) {
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        ui::CardBackground(ImVec2(pos.x + margin, pos.y + margin),
                           ImVec2(pos.x + size.x - margin, pos.y + size.y - margin),
                           24.0f, true, 1.1f);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 markPos = ImGui::GetCursorScreenPos();
        DrawMark(dl, markPos, 44.0f);
        ImGui::PushFont(ui::FontsRef().bodyStrong);
        dl->AddText(ImVec2(markPos.x + 58.0f, markPos.y + 3.0f), ui::A(c.text),
                    "XS Remote");
        ImGui::PopFont();
        ImGui::PushFont(ui::FontsRef().small);
        dl->AddText(ImVec2(markPos.x + 58.0f, markPos.y + 27.0f), ui::A(c.textDim),
                    m_registerMode ? "创建账号后即可添加设备" : "安全远程协助 · 端到端直连");
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 56.0f));

        // 服务器
        ui::Label("服务器");
        ImGui::Dummy(ImVec2(0.0f, 1.0f));
        const float contentWidth = ImGui::GetContentRegionAvail().x;
        ui::InputField("##host", nullptr, m_config.serverHost, false, 0,
                       contentWidth - 96.0f);
        ImGui::SameLine(0.0f, 8.0f);
        int port = static_cast<int>(m_config.serverPort);
        if (ui::IntField("##port", nullptr, port, 1, 65535, 88.0f)) {
            m_config.serverPort = static_cast<std::uint16_t>(port);
        }
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        {
            const ImVec2 pillPos = ImGui::GetCursorScreenPos();
            const char* label = m_connected ? "服务器在线"
                                            : (m_connecting ? "正在连接" : "服务器离线");
            const ImU32 fg = m_connected ? c.success : (m_connecting ? c.warning : c.textFaint);
            const ImU32 bg = m_connected ? c.successSoft
                                         : (m_connecting ? c.warningSoft : c.surfaceMuted);
            StatusPill(dl, pillPos, label, fg, bg, m_connecting);
        }
        ImGui::Dummy(ImVec2(0.0f, 2.0f));

        ui::InputField("##username", "用户名", m_username);
        ui::PasswordField("##password", "密码", m_password, m_showPassword);
        if (m_registerMode) {
            ui::PasswordField("##confirm", "确认密码", m_confirmPassword, m_showPassword);
            ui::InputField("##email", "邮箱", m_email);
            if (m_password.size() < 8 && !m_password.empty()) {
                ui::Caption("密码至少 8 个字符（当前 %d 位）",
                            static_cast<int>(m_password.size()));
            }
        }

        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(24.0f, 6.0f));
        ui::Toggle("##remember", "记住密码", m_rememberPassword);
        ImGui::SameLine();
        ui::Toggle("##reveal", "显示密码", m_showPassword);
        ImGui::PopStyleVar();

        if (!m_status.empty()) {
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
            const bool bad = m_status.find("失败") != std::string::npos ||
                             m_status.find("错误") != std::string::npos ||
                             m_status.find("拒绝") != std::string::npos ||
                             m_status.find("超时") != std::string::npos;
            ImGui::PushFont(ui::FontsRef().small);
            ImGui::PushStyleColor(ImGuiCol_Text,
                                  ui::Vec4(ui::A(bad ? c.danger : c.textDim)));
            ImGui::TextWrapped("%s", m_status.c_str());
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }

        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        if (ui::Button("##primary", m_registerMode ? "注册并登录" : "登录",
                       ImVec2(-1.0f, 46.0f), ButtonStyle::Primary)) {
            if (m_registerMode) {
                submitRegister();
            } else {
                submitLogin();
            }
        }
        if (ui::Button("##secondary", m_registerMode ? "返回登录" : "创建账号",
                       ImVec2(-1.0f, 42.0f), ButtonStyle::Secondary)) {
            m_registerMode = !m_registerMode;
            m_status.clear();
        }

        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        HairlineY(dl, ImGui::GetCursorScreenPos().x,
                  ImGui::GetCursorScreenPos().x + contentWidth,
                  ImGui::GetCursorScreenPos().y);
        ImGui::Dummy(ImVec2(0.0f, 14.0f));
        ui::Caption("v%s · UDP %u · %s", RA_VERSION,
                    static_cast<unsigned>(m_self.udpPort), m_self.lanIp.c_str());
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

// -----------------------------------------------------------------------------
// 设备列表
// -----------------------------------------------------------------------------
void ClientApp::drawDeviceScreen() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const auto& c = ui::Colors();
    const float fade = ui::EaseOutCubic(m_uiScreenT);
    const float offsetY = (1.0f - fade) * 12.0f;

    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x,
               viewport->WorkPos.y + kChromeHeight + offsetY - 0.0f),
        ImGuiCond_Always);
    ImGui::SetNextWindowSize(
        ImVec2(viewport->WorkSize.x, viewport->WorkSize.y - kChromeHeight),
        ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##Devices", nullptr, flags)) {
        const ImVec2 windowPos = ImGui::GetWindowPos();
        const float windowWidth = ImGui::GetWindowWidth();
        const float windowHeight = ImGui::GetWindowHeight();
        const float contentWidth = std::min(980.0f, windowWidth - 96.0f);
        const float left = (windowWidth - contentWidth) * 0.5f;
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // 顶部标题区
        const float headerY = 34.0f;
        ImGui::SetCursorPos(ImVec2(left, headerY));
        ui::TitleText("设备");
        ImGui::SetCursorPos(ImVec2(left, headerY + 38.0f));
        ImGui::PushFont(ui::FontsRef().small);
        ImGui::PushStyleColor(ImGuiCol_Text, ui::Vec4(c.textFaint));
        ImGui::TextUnformatted("同一账号下的设备可以互相发起安全会话");
        ImGui::PopStyleColor();
        ImGui::PopFont();

        ImGui::SetCursorPos(ImVec2(left + contentWidth - 116.0f, headerY + 2.0f));
        if (ui::Button("##refresh", "刷新", ImVec2(116.0f, 38.0f), ButtonStyle::Secondary,
                       Icon::Refresh)) {
            if (m_network) {
                m_network->send(common::SignalType::DeviceList, nlohmann::json::object());
            }
        }

        // 账号行
        const float accountY = headerY + 62.0f;
        const ImVec2 accountPos(left, accountY + windowPos.y);
        ImGui::PushFont(ui::FontsRef().small);
        dl->AddText(accountPos, ui::A(c.textFaint), "当前账号");
        ImGui::PopFont();
        ImGui::PushFont(ui::FontsRef().body);
        const std::string displayName =
            m_user.nickname.empty() ? m_user.username : m_user.nickname;
        dl->AddText(ImVec2(accountPos.x + 62.0f, accountPos.y - 3.0f), ui::A(c.text),
                    displayName.c_str());
        ImGui::PopFont();
        {
            const ImVec2 pillPos(accountPos.x + 62.0f + ImGui::CalcTextSize(displayName.c_str()).x + 10.0f,
                                 accountPos.y - 3.0f);
            StatusPill(dl, pillPos, m_connected ? "已连接" : "未连接",
                       m_connected ? c.success : c.danger,
                       m_connected ? c.successSoft : c.dangerSoft, m_connecting, 1.0f);
        }

        // 设备列表
        const float listTop = accountY + 46.0f;
        const float footerHeight = 52.0f;
        const float listHeight = windowHeight - listTop - footerHeight;
        const ImVec2 listMin(windowPos.x + left, windowPos.y + listTop);
        const ImVec2 listMax(listMin.x + contentWidth, listMin.y + listHeight);
        {
            ImDrawList* listDl = ImGui::GetWindowDrawList();
            const float rowHeight = 88.0f;
            const float rowGap = 12.0f;
            const float totalHeight =
                static_cast<float>(m_devices.size()) * (rowHeight + rowGap);
            const float maxScroll = std::max(0.0f, totalHeight - listHeight);
            const bool listHovered =
                ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(listMin, listMax) &&
                !ImGui::IsAnyItemHovered();
            if (listHovered && ImGui::GetIO().MouseWheel != 0.0f) {
                m_deviceScroll -= ImGui::GetIO().MouseWheel * 72.0f;
            }
            m_deviceScroll = std::clamp(m_deviceScroll, 0.0f, maxScroll);
            listDl->PushClipRect(listMin, listMax, true);
            const ImVec2 origin(listMin.x, listMin.y - m_deviceScroll);
            for (std::size_t index = 0; index < m_devices.size(); ++index) {
                const common::DeviceInfo& device = m_devices[index];
                const float appear = ui::EaseOutCubic(std::clamp(
                    m_uiScreenT * 1.6f - static_cast<float>(index) * 0.07f, 0.0f, 1.0f));
                const float rowTop =
                    origin.y + static_cast<float>(index) * (rowHeight + rowGap) +
                    (1.0f - appear) * 12.0f;
                if (rowTop + rowHeight < listMin.y + 2.0f || rowTop > listMax.y - 2.0f) {
                    continue;
                }
                const ImVec2 rowMin(origin.x, rowTop);
                const ImVec2 rowMax(rowMin.x + contentWidth, rowMin.y + rowHeight);
                const bool hovered = listHovered &&
                                     ImGui::IsMouseHoveringRect(rowMin, rowMax) &&
                                     !ImGui::IsAnyItemHovered();

                listDl->AddRectFilled(rowMin, rowMax,
                                  ui::A(ui::Mix(c.surface, c.surfaceMuted, hovered ? 0.55f : 0.0f)),
                                  18.0f);
                listDl->AddRect(rowMin, rowMax,
                            ui::A(ui::Mix(c.hairline, c.hairlineStrong, hovered ? 1.0f : 0.0f)),
                            18.0f, 0, 1.0f);

                DeviceAvatar(listDl, ImVec2(rowMin.x + 20.0f, rowMin.y + 20.0f),
                             48.0f, device.online);
                if (device.online) {
                    listDl->AddCircleFilled(ImVec2(rowMin.x + 62.0f, rowMin.y + 62.0f), 7.0f,
                                        ui::A(c.surface), 12);
                    listDl->AddCircleFilled(ImVec2(rowMin.x + 62.0f, rowMin.y + 62.0f), 4.6f,
                                        ui::A(c.success), 12);
                }

                const bool self = device.deviceId == m_self.deviceId;
                const float textX = rowMin.x + 84.0f;
                ImGui::PushFont(ui::FontsRef().bodyStrong);
                const ImVec2 nameSize = ImGui::CalcTextSize(device.name.c_str());
                float maxNameWidth = contentWidth - 84.0f - 320.0f;
                if (maxNameWidth < 80.0f) {
                    maxNameWidth = 80.0f;
                }
                listDl->PushClipRect(ImVec2(textX, rowMin.y), ImVec2(textX + maxNameWidth, rowMax.y),
                                 true);
                listDl->AddText(ImVec2(textX, rowMin.y + 20.0f), ui::A(c.text),
                            device.name.c_str());
                listDl->PopClipRect();
                ImGui::PopFont();
                if (self) {
                    ImGui::PushFont(ui::FontsRef().small);
                    const float chipX = textX + std::min(nameSize.x, maxNameWidth) + 10.0f;
                    listDl->AddRectFilled(ImVec2(chipX, rowMin.y + 21.0f),
                                      ImVec2(chipX + 42.0f, rowMin.y + 43.0f),
                                      ui::A(c.surfaceMuted), 11.0f);
                    listDl->AddText(ImVec2(chipX + 9.0f, rowMin.y + 24.0f), ui::A(c.textDim),
                                "本机");
                    ImGui::PopFont();
                }

                ImGui::PushFont(ui::FontsRef().small);
                const std::string meta =
                    fmt::format("{}  ·  {}:{}", device.os.empty() ? "Windows" : device.os,
                                device.lanIp, static_cast<unsigned>(device.udpPort));
                listDl->AddText(ImVec2(textX, rowMin.y + 50.0f), ui::A(c.textFaint),
                            meta.c_str());
                ImGui::PopFont();

                // 右侧状态与操作
                const float actionsRight = rowMax.x - 20.0f;
                const bool canConnect = device.online && !self && !m_sessionActive;
                const float connectWidth = 96.0f;
                const float fileBox = 38.0f;
                const float buttonY = rowMin.y + (rowHeight - 38.0f) * 0.5f;
                ImGui::SetCursorScreenPos(ImVec2(actionsRight - connectWidth, buttonY));
                ImGui::BeginDisabled(!canConnect);
                if (ui::Button(("##connect" + device.deviceId).c_str(), "连接",
                               ImVec2(connectWidth, 38.0f), ButtonStyle::Primary)) {
                    m_network->send(
                        common::SignalType::ConnectReq,
                        nlohmann::json{{"targetDeviceId", device.deviceId},
                                       {"forceRelay", m_config.forceRelay}});
                    m_status = "正在请求远程协助：" + device.name;
                }
                ImGui::EndDisabled();
                ImGui::SetCursorScreenPos(
                    ImVec2(actionsRight - connectWidth - fileBox - 8.0f, buttonY));
                if (ui::IconButton(("##file" + device.deviceId).c_str(), Icon::File, fileBox,
                                   "发送文件", false, ButtonStyle::Ghost, canConnect)) {
                    m_status = "文件传输在会话建立后可用";
                }

                const ImVec2 pillPos(actionsRight - connectWidth - fileBox - 8.0f - 96.0f,
                                     rowMin.y + (rowHeight - 24.0f) * 0.5f);
                StatusPill(listDl, pillPos, device.online ? "在线" : "离线",
                           device.online ? c.success : c.textFaint,
                           device.online ? c.successSoft : c.surfaceMuted, false, 1.0f);
            }

            if (m_devices.empty()) {
                const ImVec2 emptyMin(origin.x, origin.y);
                const ImVec2 emptyMax(origin.x + contentWidth, origin.y + 220.0f);
                listDl->AddRect(emptyMin, emptyMax, ui::A(c.hairline), 18.0f, 0, 1.0f);
                ui::DrawIcon(listDl, Icon::Monitor,
                             ImVec2((emptyMin.x + emptyMax.x) * 0.5f, emptyMin.y + 78.0f),
                             44.0f, ui::A(c.textFaint), 1.6f);
                ImGui::PushFont(ui::FontsRef().body);
                const char* emptyText = "还没有其他设备";
                const float textWidth = ImGui::CalcTextSize(emptyText).x;
                listDl->AddText(ImVec2((emptyMin.x + emptyMax.x - textWidth) * 0.5f,
                                   emptyMin.y + 122.0f),
                            ui::A(c.textDim), emptyText);
                ImGui::PopFont();
                ImGui::PushFont(ui::FontsRef().small);
                const char* hint = "在另一台设备上登录同一账号，它会自动出现在这里";
                const float hintWidth = ImGui::CalcTextSize(hint).x;
                listDl->AddText(ImVec2((emptyMin.x + emptyMax.x - hintWidth) * 0.5f,
                                   emptyMin.y + 150.0f),
                            ui::A(c.textFaint), hint);
                ImGui::PopFont();
            }
            listDl->PopClipRect();
        }

        // 底部状态条
        const float footerY = windowHeight - footerHeight + 16.0f;
        HairlineY(dl, windowPos.x + left, windowPos.x + left + contentWidth,
                  windowPos.y + windowHeight - footerHeight + 2.0f);
        ImGui::SetCursorPos(ImVec2(left, footerY));
        ImGui::PushFont(ui::FontsRef().small);
        ImGui::PushStyleColor(ImGuiCol_Text, ui::Vec4(c.textFaint));
        ImGui::TextUnformatted(m_status.empty() ? "就绪" : m_status.c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
        {
            char right[192]{};
            std::snprintf(right, sizeof(right), "延迟 %.1f ms   ·   设备 %s   ·   %s:%u",
                          static_cast<double>(m_lastPingMs), m_self.name.c_str(),
                          m_config.serverHost.c_str(),
                          static_cast<unsigned>(m_config.serverPort));
            ImGui::PushFont(ui::FontsRef().small);
            const float textWidth = ImGui::CalcTextSize(right).x;
            ImGui::SetCursorPos(ImVec2(left + contentWidth - textWidth, footerY));
            ImGui::PushStyleColor(ImGuiCol_Text, ui::Vec4(c.textFaint));
            ImGui::TextUnformatted(right);
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// -----------------------------------------------------------------------------
// 设置
// -----------------------------------------------------------------------------
void ClientApp::drawSettingsWindow() {
    const auto& c = ui::Colors();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 workMin = viewport->WorkPos;
    m_settingsOpen = std::min(1.0f, m_settingsOpen + ui::Dt() / 0.22f);
    const float open = ui::EaseOutCubic(m_settingsOpen);

    if (!ImGui::IsPopupOpen("##SettingsModal") && m_showSettings) {
        ImGui::OpenPopup("##SettingsModal");
    }
    const float panelWidth = std::min(880.0f, viewport->WorkSize.x - 96.0f);
    const float panelHeight = std::min(640.0f, viewport->WorkSize.y - 120.0f);
    const float offsetY = (1.0f - open) * 14.0f;
    ImGui::SetNextWindowPos(
        ImVec2(workMin.x + viewport->WorkSize.x * 0.5f,
               workMin.y + viewport->WorkSize.y * 0.5f + offsetY),
        ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(panelWidth, panelHeight), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    constexpr ImGuiWindowFlags panelFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoScrollbar;
    if (!ImGui::BeginPopupModal("##SettingsModal", nullptr, panelFlags)) {
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        return;
    }
    if (!m_showSettings) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        return;
    }
    {
    {
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ui::CardBackground(pos, ImVec2(pos.x + size.x, pos.y + size.y), 22.0f, true, 1.3f);

        constexpr float railWidth = 196.0f;
        // 左栏底色（只圆左侧两角）
        dl->AddRectFilled(pos, ImVec2(pos.x + railWidth, pos.y + size.y),
                          ui::A(c.surfaceMuted), 22.0f);
        dl->AddRectFilled(ImVec2(pos.x + railWidth - 24.0f, pos.y), 
                          ImVec2(pos.x + railWidth, pos.y + size.y), ui::A(c.surfaceMuted));
        dl->AddLine(ImVec2(pos.x + railWidth, pos.y),
                    ImVec2(pos.x + railWidth, pos.y + size.y), ui::A(c.hairline), 1.0f);

        ImGui::SetCursorScreenPos(ImVec2(pos.x + 22.0f, pos.y + 26.0f));
        ui::TitleText("设置");

        const char* tabNames[] = {"设备", "网络", "画质", "外观", "安全", "通用"};
        const Icon tabIcons[] = {Icon::Monitor, Icon::Wifi, Icon::Sliders,
                                 Icon::Eye,     Icon::Shield, Icon::Grid};
        for (int i = 0; i < 6; ++i) {
            const ImVec2 itemMin(pos.x + 12.0f, pos.y + 78.0f + i * 44.0f);
            const ImVec2 itemSize(railWidth - 24.0f, 38.0f);
            ImGui::SetCursorScreenPos(itemMin);
            const bool pressed = ImGui::InvisibleButton(
                (std::string("##tab") + std::to_string(i)).c_str(), itemSize);
            const bool hovered = ImGui::IsItemHovered();
            const ImGuiID itemId = ImGui::GetItemID();
            const float hover = ui::Animate(itemId, hovered ? 1.0f : 0.0f, 22.0f);
            const bool active = m_settingsTab == i;
            const float selected = ui::Animate(itemId ^ 0x2b1f, active ? 1.0f : 0.0f, 24.0f);
            const ImU32 background = active ? c.surface
                                            : ui::Mix(0, c.surfaceHover, hover);
            if ((background >> IM_COL32_A_SHIFT) != 0) {
                dl->AddRectFilled(itemMin, ImVec2(itemMin.x + itemSize.x,
                                                 itemMin.y + itemSize.y),
                                  ui::A(background), 12.0f);
            }
            const ImU32 itemColor = ui::Mix(c.textDim, c.text,
                                            std::clamp(selected + hover * 0.5f, 0.0f, 1.0f));
            ui::DrawIcon(dl, tabIcons[i],
                         ImVec2(itemMin.x + 20.0f, itemMin.y + itemSize.y * 0.5f), 18.0f,
                         ui::A(itemColor), 1.6f);
            ImGui::PushFont(ui::FontsRef().body);
            dl->AddText(ImVec2(itemMin.x + 42.0f,
                               itemMin.y + (itemSize.y - ImGui::GetFontSize()) * 0.5f),
                        ui::A(itemColor), tabNames[i]);
            ImGui::PopFont();
            if (pressed) {
                m_settingsTab = i;
            }
            if (hovered) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            }
        }

        ImGui::PushFont(ui::FontsRef().small);
        dl->AddText(ImVec2(pos.x + 22.0f, pos.y + size.y - 34.0f), ui::A(c.textFaint),
                    "XS Remote  v" RA_VERSION);
        ImGui::PopFont();

        // 右上关闭
        ImGui::SetCursorScreenPos(ImVec2(pos.x + size.x - 54.0f, pos.y + 18.0f));
        if (ui::IconButton("##closeSettings", Icon::Close, 34.0f, "关闭", false,
                           ButtonStyle::Ghost)) {
            m_showSettings = false;
        }

        const float contentX = pos.x + railWidth + 28.0f;
        const float contentWidth = std::min(560.0f, size.x - railWidth - 56.0f);
        const float footerHeight = 74.0f;
        const float contentTop = pos.y + 30.0f;
        const float contentHeight = size.y - footerHeight - 30.0f;

        ImGui::SetCursorScreenPos(ImVec2(contentX, contentTop));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 10.0f));
        ImGui::BeginChild("##settingsScroll", ImVec2(contentWidth, contentHeight), false,
                          ImGuiWindowFlags_NoBackground);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 8.0f));

        if (m_settingsTab == 0) {
            ui::SectionTitle("设备", "这台电脑在设备列表中的显示名称");
            ImGui::Dummy(ImVec2(0.0f, 6.0f));
            ui::InputField("##deviceName", "设备名称", m_config.deviceName);
            ImGui::Dummy(ImVec2(0.0f, 10.0f));
            ui::Label("设备 ID");
            ImGui::PushFont(ui::FontsRef().body);
            ImGui::PushStyleColor(ImGuiCol_Text, ui::Vec4(c.textDim));
            ImGui::TextUnformatted(m_config.deviceId.c_str());
            ImGui::PopStyleColor();
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0.0f, 14.0f));
            ui::Caption("设备 ID 用于同账号设备之间互相识别，请勿随意修改。");
        } else if (m_settingsTab == 1) {
            ui::SectionTitle("网络", "服务器地址、端口与传输策略");
            ImGui::Dummy(ImVec2(0.0f, 6.0f));
            ui::InputField("##serverHost", "服务器地址", m_config.serverHost);
            int port = static_cast<int>(m_config.serverPort);
            ImGui::SetNextItemWidth(160.0f);
            if (ui::IntField("##serverPort", "服务器端口", port, 1, 65535)) {
                m_config.serverPort = static_cast<std::uint16_t>(port);
            }
            ImGui::Dummy(ImVec2(0.0f, 6.0f));
            ui::Toggle("##tls", "启用 TLS 加密", m_config.tlsEnabled);
            ui::InputField("##caFile", "CA 证书文件（PEM）", m_config.tlsCaFile);
            ui::InputField("##tlsName", "证书主机名", m_config.tlsServerName);
            ui::Toggle("##insecure", "跳过证书校验（仅调试）", m_config.tlsInsecure);
            ui::Caption("TLS 设置保存后需要重启客户端生效");
            ImGui::Dummy(ImVec2(0.0f, 8.0f));
            ui::Toggle("##forceRelay", "强制中继（跳过 P2P 直连）", m_config.forceRelay);
            int udpStart = m_config.udpPortStart;
            int udpEnd = m_config.udpPortEnd;
            ImGui::SetNextItemWidth(160.0f);
            if (ui::IntField("##udpStart", "UDP 起始端口", udpStart, 1, 65535)) {
                m_config.udpPortStart = static_cast<std::uint16_t>(udpStart);
            }
            ImGui::SetNextItemWidth(160.0f);
            if (ui::IntField("##udpEnd", "UDP 结束端口", udpEnd, 1, 65535)) {
                m_config.udpPortEnd = static_cast<std::uint16_t>(udpEnd);
            }
            ui::SliderIntField("##bitrate", "最大码率（Mbps）", m_config.maxBitrateMbps, 2,
                               200);
            ui::SliderIntField("##jitter", "抖动缓冲（帧）", m_config.jitterFrames, 0, 3);
        } else if (m_settingsTab == 2) {
            ui::SectionTitle("画质", "默认编码质量与采集参数");
            ImGui::Dummy(ImVec2(0.0f, 10.0f));
            ui::SliderIntField("##quality", "默认画质（映射为 H.264 码率）",
                               m_config.jpegQuality, 1, 100);
            ImGui::Dummy(ImVec2(0.0f, 10.0f));
            ui::Label("默认帧率");
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
            static const char* fpsNames[] = {"5", "15", "30", "60", "120"};
            static const int fpsValues[] = {5, 15, 30, 60, 120};
            int fpsIndex = 2;
            for (int i = 0; i < 5; ++i) {
                if (fpsValues[i] == m_config.fps) {
                    fpsIndex = i;
                }
            }
            if (ui::Segmented("##fps", fpsIndex, fpsNames, 5, contentWidth, 38.0f)) {
                m_config.fps = fpsValues[fpsIndex];
            }
            ImGui::Dummy(ImVec2(0.0f, 12.0f));
            ui::SliderIntField("##captureScale", "采集缩放（%）",
                               m_config.captureScalePercent, 50, 100);
        } else if (m_settingsTab == 3) {
            ui::SectionTitle("外观", "主题、强调色与背景");
            ImGui::Dummy(ImVec2(0.0f, 10.0f));
            ui::Label("主题");
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
            static const char* themeNames[] = {"浅色", "深色"};
            int themeIndex = m_config.theme == "light" ? 0 : 1;
            if (ui::Segmented("##theme", themeIndex, themeNames, 2, 220.0f, 38.0f)) {
                m_config.theme = themeIndex == 0 ? "light" : "dark";
                ui::ApplyTheme(themeIndex == 1, m_config.accentColor);
            }
            ImGui::Dummy(ImVec2(0.0f, 12.0f));
            ui::Label("强调色");
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
            {
                float accent[3] = {((m_config.accentColor >> 16) & 0xFF) / 255.0f,
                                   ((m_config.accentColor >> 8) & 0xFF) / 255.0f,
                                   (m_config.accentColor & 0xFF) / 255.0f};
                ImGui::SetNextItemWidth(180.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
                if (ImGui::ColorEdit3("##accent", accent,
                                      ImGuiColorEditFlags_NoInputs |
                                          ImGuiColorEditFlags_PickerHueWheel)) {
                    m_config.accentColor =
                        (static_cast<std::uint32_t>(accent[0] * 255.0f) << 16) |
                        (static_cast<std::uint32_t>(accent[1] * 255.0f) << 8) |
                        static_cast<std::uint32_t>(accent[2] * 255.0f);
                    ui::ApplyTheme(m_config.theme != "light", m_config.accentColor);
                }
                ImGui::PopStyleVar();
            }
            {
                ui::Toggle("##useBackground", "使用背景图片（高斯模糊）",
                           m_config.useBackground);
                if (m_config.useBackground) {
                    ImGui::Dummy(ImVec2(0.0f, 6.0f));
                    ui::InputField("##backgroundPath", "背景图片", m_config.backgroundPath,
                                   false, 0, ImGui::GetContentRegionAvail().x - 44.0f);
                    ImGui::SameLine(0.0f, 6.0f);
                    if (ui::Button("##browseBg", "...", ImVec2(36.0f, 44.0f),
                                   ButtonStyle::Secondary)) {
                        const auto files = chooseFiles();
                        if (!files.empty()) {
                            m_config.backgroundPath = files.front().string();
                            if (m_background) {
                                (void)m_background->update(files.front(),
                                                           m_config.blurRadius);
                            }
                        }
                    }
                    ui::SliderFloatField("##blur", "模糊半径", m_config.blurRadius, 0.0f,
                                         32.0f, "%.0f");
                    ui::SliderFloatField("##overlay", "背景遮罩", m_config.overlayOpacity,
                                         0.0f, 1.0f, "%.2f");
                }
            }
        } else if (m_settingsTab == 4) {
            ui::SectionTitle("安全", "连接确认、剪贴板与访问控制");
            ImGui::Dummy(ImVec2(0.0f, 10.0f));
            ui::Toggle("##consent", "需要本机确认才能被控制", m_config.requireConsent);
            ImGui::Dummy(ImVec2(0.0f, 6.0f));
            ui::Toggle("##clipboard", "同步剪贴板文本", m_config.clipboardSync);
            ImGui::Dummy(ImVec2(0.0f, 10.0f));
            ui::InputField("##allowedIps", "IP 白名单（逗号分隔）", m_config.allowedIps);
            ui::Caption("留空表示不限制来源；支持 192.168.1.* 与 CIDR 写法。");
        } else {
            ui::SectionTitle("通用", "启动与窗口行为");
            ImGui::Dummy(ImVec2(0.0f, 10.0f));
            ui::Toggle("##autoStart", "开机自动启动", m_config.autoStart);
            ImGui::Dummy(ImVec2(0.0f, 6.0f));
            ui::Toggle("##minimizeToTray", "最小化到系统托盘", m_config.minimizeToTray);
            ImGui::Dummy(ImVec2(0.0f, 6.0f));
            ui::Toggle("##closeToTray", "关闭窗口时最小化到托盘", m_config.closeToTray);
        }

        ImGui::PopStyleVar();
        ImGui::EndChild();
        ImGui::PopStyleVar(2);

        // 底部按钮
        HairlineY(dl, contentX, contentX + contentWidth,
                  pos.y + size.y - footerHeight + 4.0f);
        ImGui::SetCursorScreenPos(ImVec2(contentX + contentWidth - 236.0f,
                                         pos.y + size.y - footerHeight + 18.0f));
        if (ui::Button("##cancel", "取消", ImVec2(110.0f, 40.0f), ButtonStyle::Ghost)) {
            m_showSettings = false;
        }
        ImGui::SetCursorScreenPos(ImVec2(contentX + contentWidth - 116.0f,
                                         pos.y + size.y - footerHeight + 18.0f));
        if (ui::Button("##save", "保存", ImVec2(116.0f, 40.0f), ButtonStyle::Primary)) {
            updateSelfDeviceJson();
            const auto saved = common::saveClientConfig(m_configPath, m_config);
            if (saved) {
                m_status = "设置已保存";
                updateAutoStart();
                if (m_loggedIn) {
                    m_network->send(common::SignalType::DeviceUpdate,
                                    nlohmann::json{{"name", m_config.deviceName}});
                }
                ui::ApplyTheme(m_config.theme != "light", m_config.accentColor);
                if (m_background) {
                    const auto loaded = m_background->update(
                        std::filesystem::path(m_config.backgroundPath),
                        m_config.blurRadius);
                    if (!loaded) {
                        m_status = "背景图片载入失败：" + loaded.error();
                    }
                }
            } else {
                m_status = "保存失败：" + saved.error();
            }
            m_showSettings = false;
        }
    }
    }
    ImGui::EndPopup();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// -----------------------------------------------------------------------------
// 被控请求弹窗
// -----------------------------------------------------------------------------
void ClientApp::drawIncomingRequest() {
    if (m_pendingRequest.active &&
        std::chrono::steady_clock::now() >= m_pendingRequest.deadline) {
        rejectIncoming();
        return;
    }
    if (!m_pendingRequest.active && !ImGui::IsPopupOpen("##IncomingModal")) {
        return;
    }
    const auto& c = ui::Colors();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 workMin = viewport->WorkPos;

    if (m_pendingRequest.active && !ImGui::IsPopupOpen("##IncomingModal")) {
        ImGui::OpenPopup("##IncomingModal");
    }
    const float cardWidth = 400.0f;
    ImGui::SetNextWindowPos(
        ImVec2(workMin.x + viewport->WorkSize.x * 0.5f,
               workMin.y + viewport->WorkSize.y * 0.5f),
        ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(cardWidth, 0.0f), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(30.0f, 28.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    constexpr ImGuiWindowFlags cardFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_AlwaysAutoResize;
    if (!ImGui::BeginPopupModal("##IncomingModal", nullptr, cardFlags)) {
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        return;
    }
    if (!m_pendingRequest.active) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        return;
    }
    {
    {
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ui::CardBackground(pos, ImVec2(pos.x + size.x, pos.y + size.y), 22.0f, true, 1.3f);

        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            m_pendingRequest.deadline - std::chrono::steady_clock::now());
        const float remainingFraction = std::clamp(
            static_cast<float>(remaining.count()) / 30000.0f, 0.0f, 1.0f);

        const ImVec2 center(pos.x + size.x * 0.5f, pos.y + 66.0f);
        dl->AddCircleFilled(center, 30.0f, ui::A(c.surfaceMuted), 40);
        ui::DrawIcon(dl, Icon::Shield, center, 26.0f, ui::A(c.text), 1.7f);
        dl->PathArcTo(center, 36.0f, -kPi * 0.5f,
                      -kPi * 0.5f + remainingFraction * kPi * 2.0f, 64);
        dl->PathStroke(ui::A(c.accent), 0, 2.4f);

        ImGui::SetCursorPos(ImVec2(0.0f, 108.0f));
        ImGui::PushFont(ui::FontsRef().bodyStrong);
        {
            const std::string title =
                (m_pendingRequest.peerName.empty() ? "未知设备" : m_pendingRequest.peerName) +
                " 请求远程控制";
            const float width = ImGui::CalcTextSize(title.c_str()).x;
            ImGui::SetCursorPosX((size.x - width) * 0.5f);
            ImGui::PushStyleColor(ImGuiCol_Text, ui::Vec4(c.text));
            ImGui::TextUnformatted(title.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        ImGui::PushFont(ui::FontsRef().small);
        {
            const char* hint = "接受后对方可以查看屏幕并操作本机";
            const float width = ImGui::CalcTextSize(hint).x;
            ImGui::SetCursorPosX((size.x - width) * 0.5f);
            ImGui::PushStyleColor(ImGuiCol_Text, ui::Vec4(c.textFaint));
            ImGui::TextUnformatted(hint);
            ImGui::PopStyleColor();
        }
        {
            const std::string countdown = fmt::format(
                "{} 秒后自动拒绝",
                static_cast<long long>(std::max<std::int64_t>(
                    0, std::chrono::duration_cast<std::chrono::seconds>(remaining).count())));
            const float width = ImGui::CalcTextSize(countdown.c_str()).x;
            ImGui::SetCursorPosX((size.x - width) * 0.5f);
            ImGui::PushStyleColor(ImGuiCol_Text, ui::Vec4(c.textFaint));
            ImGui::TextUnformatted(countdown.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 18.0f));
        if (ui::Button("##reject", "拒绝", ImVec2((size.x - 68.0f) * 0.5f, 44.0f),
                       ButtonStyle::Secondary)) {
            rejectIncoming();
        }
        ImGui::SameLine(0.0f, 10.0f);
        if (ui::Button("##accept", "接受", ImVec2(-1.0f, 44.0f), ButtonStyle::Primary)) {
            acceptIncoming();
        }
    }
    }
    ImGui::EndPopup();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// 对话框层：负责提供 ID 栈并绘制设置/来电两个模态。
void ClientApp::drawDialogLayer() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->WorkSize, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    constexpr ImGuiWindowFlags hostFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoFocusOnAppearing;
    ImGui::Begin("##DialogHost", nullptr, hostFlags);
    if (m_showSettings) {
        drawSettingsWindow();
    }
    drawIncomingRequest();
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// -----------------------------------------------------------------------------
// 会话界面
// -----------------------------------------------------------------------------
void ClientApp::drawSessionOverlay() {
    const auto& c = ui::Colors();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float width = viewport->WorkSize.x;
    const float height = viewport->WorkSize.y - kChromeHeight;

    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x, viewport->WorkPos.y + kChromeHeight),
        ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 14));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##Session", nullptr, flags)) {
        const ImVec2 windowPos = ImGui::GetWindowPos();
        const float contentWidth = ImGui::GetWindowWidth() - 32.0f;
        ImDrawList* dl = ImGui::GetWindowDrawList();

        if (m_sessionControlled) {
            const ImVec2 cardSize(560.0f, 300.0f);
            const ImVec2 cardMin(windowPos.x + (ImGui::GetWindowWidth() - cardSize.x) * 0.5f,
                                 windowPos.y + (ImGui::GetWindowHeight() - cardSize.y) * 0.5f);
            const ImVec2 cardMax(cardMin.x + cardSize.x, cardMin.y + cardSize.y);
            ui::CardBackground(cardMin, cardMax, 22.0f, true, 1.0f);
            const ImVec2 iconCenter(cardMin.x + cardSize.x * 0.5f, cardMin.y + 66.0f);
            dl->AddCircleFilled(iconCenter, 28.0f, ui::A(c.warningSoft), 40);
            ui::DrawIcon(dl, Icon::Shield, iconCenter, 24.0f, ui::A(c.warning), 1.7f);
            ImGui::PushFont(ui::FontsRef().bodyStrong);
            const std::string title = "此设备正在被远程控制";
            dl->AddText(ImVec2(cardMin.x + (cardSize.x - ImGui::CalcTextSize(title.c_str()).x) * 0.5f,
                               cardMin.y + 112.0f),
                        ui::A(c.text), title.c_str());
            ImGui::PopFont();
            ImGui::PushFont(ui::FontsRef().small);
            const std::string peer = m_sessionPeer.name + " 已连接";
            dl->AddText(ImVec2(cardMin.x + (cardSize.x - ImGui::CalcTextSize(peer.c_str()).x) * 0.5f,
                               cardMin.y + 140.0f),
                        ui::A(c.textDim), peer.c_str());
            const char* line1 = "所有远程输入都会在本机注入";
            const char* line2 = "按 Ctrl + Alt + Shift + Q 立即结束会话";
            dl->AddText(ImVec2(cardMin.x + (cardSize.x - ImGui::CalcTextSize(line1).x) * 0.5f,
                               cardMin.y + 170.0f),
                        ui::A(c.textFaint), line1);
            dl->AddText(ImVec2(cardMin.x + (cardSize.x - ImGui::CalcTextSize(line2).x) * 0.5f,
                               cardMin.y + 192.0f),
                        ui::A(c.textFaint), line2);
            ImGui::PopFont();

            ImGui::SetCursorScreenPos(ImVec2(cardMin.x + 40.0f, cardMax.y - 62.0f));
            if (ui::Button("##endControlled", "断开连接", ImVec2(220.0f, 42.0f),
                           ButtonStyle::Danger)) {
                endSession("user_request");
                ImGui::End();
                ImGui::PopStyleColor();
                ImGui::PopStyleVar();
                return;
            }
            ImGui::SameLine(0.0f, 12.0f);
            if (ui::Button("##sendControlled", "发送文件", ImVec2(220.0f, 42.0f),
                           ButtonStyle::Secondary)) {
                const auto paths = chooseFiles();
                std::string error;
                if (!paths.empty() && m_fileService &&
                    m_fileService->sendPaths(paths, error)) {
                    m_showFileTransfer = true;
                } else if (!error.empty()) {
                    m_status = "文件传输：" + error;
                }
            }
        } else {
            const SessionStats stats = m_session ? m_session->stats() : SessionStats{};

            // 浮动工具栏
            const ImVec2 toolbarMin(windowPos.x + 16.0f, windowPos.y + 14.0f);
            const ImVec2 toolbarMax(toolbarMin.x + contentWidth, toolbarMin.y + 56.0f);
            ui::Shadow(dl, toolbarMin, toolbarMax, 16.0f, 0.9f, 10.0f);
            dl->AddRectFilled(toolbarMin, toolbarMax, ui::A(c.surface), 16.0f);
            dl->AddRect(toolbarMin, toolbarMax, ui::A(c.hairline), 16.0f, 0, 1.0f);

            ImGui::SetCursorScreenPos(ImVec2(toolbarMin.x + 16.0f, toolbarMin.y + 9.0f));
            if (stats.monitorCount > 1) {
                int monitor = std::clamp(m_selectedMonitor, 0, stats.monitorCount - 1);
                char preview[32]{};
                std::snprintf(preview, sizeof(preview), "显示器 %d", monitor + 1);
                ImGui::SetNextItemWidth(120.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 8.0f));
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::Vec4(ui::A(c.surfaceMuted)));
                if (ImGui::BeginCombo("##monitor", preview)) {
                    for (int i = 0; i < stats.monitorCount; ++i) {
                        char label[32]{};
                        std::snprintf(label, sizeof(label), "显示器 %d", i + 1);
                        if (ImGui::Selectable(label, i == monitor)) {
                            m_selectedMonitor = i;
                            if (m_session) {
                                m_session->selectMonitor(i);
                            }
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::PopStyleColor();
                ImGui::PopStyleVar();
                ImGui::SameLine(0.0f, 8.0f);
            }
            {
                const char* fpsItems[] = {"5 FPS", "15 FPS", "30 FPS", "60 FPS", "120 FPS"};
                const int fpsValues[] = {5, 15, 30, 60, 120};
                int fpsIndex = 2;
                for (int i = 0; i < 5; ++i) {
                    if (fpsValues[i] == m_sessionFps) {
                        fpsIndex = i;
                    }
                }
                ImGui::SetNextItemWidth(110.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 8.0f));
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::Vec4(ui::A(c.surfaceMuted)));
                if (ImGui::BeginCombo("##fps", fpsItems[fpsIndex])) {
                    for (int i = 0; i < 5; ++i) {
                        if (ImGui::Selectable(fpsItems[i], i == fpsIndex)) {
                            m_sessionFps = fpsValues[i];
                            if (m_session) {
                                m_session->setFps(m_sessionFps);
                            }
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::PopStyleColor();
                ImGui::PopStyleVar();
                ImGui::SameLine(0.0f, 12.0f);
            }
            if (CompactSlider("##quality", "画质", m_sessionQuality, 1, 100, 168.0f)) {
                if (m_session) {
                    m_session->setQuality(m_sessionQuality);
                }
            }
            ImGui::SameLine(0.0f, 12.0f);
            if (ui::IconButton("##fit", Icon::Expand, 38.0f,
                               m_fitToWindow ? "原始大小" : "适应窗口", m_fitToWindow,
                               ButtonStyle::Quiet)) {
                m_fitToWindow = !m_fitToWindow;
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (ui::IconButton("##sendFiles", Icon::File, 38.0f, "发送文件", false,
                               ButtonStyle::Quiet)) {
                const auto paths = chooseFiles();
                std::string error;
                if (!paths.empty() && m_fileService &&
                    m_fileService->sendPaths(paths, error)) {
                    m_showFileTransfer = true;
                } else if (!error.empty()) {
                    m_status = "文件传输：" + error;
                }
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (ui::IconButton("##sendFolder", Icon::Folder, 38.0f, "发送文件夹", false,
                               ButtonStyle::Quiet)) {
                const auto folder = chooseFolder();
                std::string error;
                if (!folder.empty() && m_fileService &&
                    m_fileService->sendPaths({folder}, error)) {
                    m_showFileTransfer = true;
                } else if (!error.empty()) {
                    m_status = "文件传输：" + error;
                }
            }

            const float endWidth = 96.0f;
            ImGui::SetCursorScreenPos(
                ImVec2(toolbarMax.x - endWidth - 12.0f, toolbarMin.y + 10.0f));
            if (ui::Button("##endSession", "断开", ImVec2(endWidth, 36.0f),
                           ButtonStyle::Danger)) {
                endSession("user_request");
                ImGui::End();
                ImGui::PopStyleColor();
                ImGui::PopStyleVar();
                return;
            }

            // 视频区
            const float videoTop = toolbarMax.y + 12.0f;
            const float statsHeight = 40.0f;
            const float videoHeight =
                windowPos.y + ImGui::GetWindowHeight() - 14.0f - statsHeight - 10.0f - videoTop;
            const ImVec2 videoMin(windowPos.x + 16.0f, videoTop);
            const ImVec2 videoMax(videoMin.x + contentWidth, videoTop + videoHeight);
            dl->AddRectFilled(videoMin, videoMax, IM_COL32(10, 11, 14, 255), 16.0f);

            ImGui::SetCursorScreenPos(videoMin);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            ImGui::BeginChild("##RemoteViewport", ImVec2(contentWidth, videoHeight), false,
                              ImGuiWindowFlags_NoScrollbar |
                                  ImGuiWindowFlags_NoBackground);
            const ImVec2 childSize = ImGui::GetContentRegionAvail();
            if (m_videoTexture && m_videoTexture->valid() && m_videoTexture->width() > 0) {
                const float textureWidth = static_cast<float>(m_videoTexture->width());
                const float textureHeight = static_cast<float>(m_videoTexture->height());
                float scale = std::min(childSize.x / textureWidth,
                                       childSize.y / textureHeight);
                if (!m_fitToWindow) {
                    scale = 1.0f;
                }
                const ImVec2 imageSize(textureWidth * scale, textureHeight * scale);
                const ImVec2 cursor(std::max(0.0f, (childSize.x - imageSize.x) * 0.5f),
                                    std::max(0.0f, (childSize.y - imageSize.y) * 0.5f));
                ImGui::SetCursorPos(cursor);
                ImGui::Image(m_videoTexture->textureId(), imageSize);
                const bool hovered = ImGui::IsItemHovered();
                const ImVec2 imageMin = ImGui::GetItemRectMin();
                const ImVec2 imageMax = ImGui::GetItemRectMax();
                const ImGuiIO& io = ImGui::GetIO();
                if (hovered) {
                    const float normalizedX =
                        std::clamp((io.MousePos.x - imageMin.x) /
                                       std::max(1.0f, imageMax.x - imageMin.x),
                                   0.0f, 1.0f);
                    const float normalizedY =
                        std::clamp((io.MousePos.y - imageMin.y) /
                                       std::max(1.0f, imageMax.y - imageMin.y),
                                   0.0f, 1.0f);
                    const float pixelX = normalizedX * 65535.0f;
                    const float pixelY = normalizedY * 65535.0f;
                    if (m_session && (std::abs(pixelX - m_lastRemoteMouseX) >= 1.0f ||
                                      std::abs(pixelY - m_lastRemoteMouseY) >= 1.0f)) {
                        InputEvent event;
                        event.type = InputEventType::MouseMove;
                        event.monitor = static_cast<std::uint16_t>(m_selectedMonitor);
                        event.x = static_cast<std::int32_t>(pixelX);
                        event.y = static_cast<std::int32_t>(pixelY);
                        m_session->sendInput(event);
                        m_lastRemoteMouseX = pixelX;
                        m_lastRemoteMouseY = pixelY;
                    }
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        InputEvent event;
                        event.type = InputEventType::MouseButton;
                        event.flags = 1;
                        event.data = kMouseButtonLeft;
                        m_session->sendInput(event);
                    }
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                        InputEvent event;
                        event.type = InputEventType::MouseButton;
                        event.flags = 1;
                        event.data = kMouseButtonRight;
                        m_session->sendInput(event);
                    }
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
                        InputEvent event;
                        event.type = InputEventType::MouseButton;
                        event.flags = 1;
                        event.data = kMouseButtonMiddle;
                        m_session->sendInput(event);
                    }
                    if (io.MouseWheel != 0.0f) {
                        InputEvent event;
                        event.type = InputEventType::MouseWheel;
                        event.data = static_cast<std::int32_t>(io.MouseWheel * 120.0f);
                        m_session->sendInput(event);
                    }
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    InputEvent event;
                    event.type = InputEventType::MouseButton;
                    event.flags = 0;
                    event.data = kMouseButtonLeft;
                    m_session->sendInput(event);
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                    InputEvent event;
                    event.type = InputEventType::MouseButton;
                    event.flags = 0;
                    event.data = kMouseButtonRight;
                    m_session->sendInput(event);
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Middle)) {
                    InputEvent event;
                    event.type = InputEventType::MouseButton;
                    event.flags = 0;
                    event.data = kMouseButtonMiddle;
                    m_session->sendInput(event);
                }
                if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
                    for (int key = 1; key < 256; ++key) {
                        if (key >= VK_LBUTTON && key <= VK_XBUTTON2) {
                            continue;
                        }
                        const bool down = (::GetAsyncKeyState(key) & 0x8000) != 0;
                        if (down != m_lastKeyState[static_cast<std::size_t>(key)]) {
                            m_lastKeyState[static_cast<std::size_t>(key)] = down;
                            InputEvent event;
                            event.type = InputEventType::Key;
                            event.flags = down ? 1 : 0;
                            event.data = key;
                            m_session->sendInput(event);
                        }
                    }
                }
            } else {
                ui::DrawIcon(dl, Icon::Monitor,
                             ImVec2(videoMin.x + contentWidth * 0.5f,
                                    videoMin.y + videoHeight * 0.5f - 18.0f),
                             46.0f, IM_COL32(255, 255, 255, 45), 1.6f);
                ImGui::PushFont(ui::FontsRef().small);
                const char* waiting =
                    stats.packetsReceived == 0
                        ? "未收到视频包：检查 UDP 8444 / 41000-41050 防火墙"
                        : "已收到视频包，正在等待可解码帧";
                const float textWidth = ImGui::CalcTextSize(waiting).x;
                dl->AddText(ImVec2(videoMin.x + (contentWidth - textWidth) * 0.5f,
                                   videoMin.y + videoHeight * 0.5f + 18.0f),
                            IM_COL32(255, 255, 255, 90), waiting);
                ImGui::PopFont();
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();

            // 统计
            const float statsY = videoMax.y + 10.0f;
            ImGui::SetCursorScreenPos(ImVec2(videoMin.x + 4.0f, statsY));
            ImGui::PushFont(ui::FontsRef().small);
            ImGui::PushStyleColor(ImGuiCol_Text, ui::Vec4(c.textDim));
            ImGui::Text(
                "帧率 %.0f   ·   码率 %.2f / %.1f Mbps   ·   延迟 %.1f ms   ·   丢包 %.1f%%   "
                "·   RTT %d ms   ·   %d×%d",
                static_cast<double>(stats.fps),
                static_cast<double>(stats.megabitsPerSecond),
                stats.targetBitrateKbps / 1000.0, static_cast<double>(stats.latencyMs),
                stats.lossPermille / 10.0, stats.rttMs, stats.width, stats.height);
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// -----------------------------------------------------------------------------
// 文件传输
// -----------------------------------------------------------------------------
void ClientApp::drawFileTransferWindow() {
    if (!m_showFileTransfer || !m_fileService) {
        return;
    }
    const auto& c = ui::Colors();
    const auto progress = m_fileService->progress();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float width = 368.0f;
    const float height = 172.0f;
    const ImVec2 pos(viewport->WorkPos.x + viewport->WorkSize.x - width - 24.0f,
                     viewport->WorkPos.y + viewport->WorkSize.y - height - 24.0f);
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 18.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##FileTransfer", nullptr, flags)) {
        const ImVec2 windowPos = ImGui::GetWindowPos();
        const ImVec2 windowSize = ImGui::GetWindowSize();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ui::CardBackground(windowPos, ImVec2(windowPos.x + windowSize.x,
                                             windowPos.y + windowSize.y),
                           18.0f, true, 1.1f);

        ImGui::PushFont(ui::FontsRef().bodyStrong);
        ImGui::PushStyleColor(ImGuiCol_Text, ui::Vec4(c.text));
        ImGui::TextUnformatted("文件传输");
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(ImVec2(windowPos.x + windowSize.x - 46.0f,
                                         windowPos.y + 10.0f));
        if (ui::IconButton("##closeFile", Icon::Close, 30.0f, "关闭", false,
                           ButtonStyle::Quiet)) {
            m_showFileTransfer = false;
        }

        ImGui::SetCursorPos(ImVec2(22.0f, 54.0f));
        ImGui::PushFont(ui::FontsRef().small);
        ImGui::PushStyleColor(
            ImGuiCol_Text,
            ui::Vec4(progress.failed ? c.danger : (progress.active ? c.textDim : c.textFaint)));
        const std::string message = progress.message.empty() ? "空闲" : progress.message;
        ImGui::TextUnformatted(message.c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();

        ImGui::SetCursorPos(ImVec2(22.0f, 78.0f));
        ui::Progress(progress.totalBytes == 0
                         ? 0.0f
                         : static_cast<float>(
                               static_cast<double>(progress.transferredBytes) /
                               static_cast<double>(progress.totalBytes)),
                     ImVec2(width - 44.0f, 6.0f));

        ImGui::SetCursorPos(ImVec2(22.0f, 94.0f));
        ImGui::PushFont(ui::FontsRef().small);
        ImGui::PushStyleColor(ImGuiCol_Text, ui::Vec4(c.textFaint));
        ImGui::Text("%.1f / %.1f MB   ·   %.2f MB/s",
                    static_cast<double>(progress.transferredBytes) / (1024.0 * 1024.0),
                    static_cast<double>(progress.totalBytes) / (1024.0 * 1024.0),
                    progress.bytesPerSecond / (1024.0 * 1024.0));
        ImGui::PopStyleColor();
        ImGui::PopFont();

        if (!progress.currentFile.empty()) {
            ImGui::SetCursorPos(ImVec2(22.0f, 118.0f));
            ImGui::PushFont(ui::FontsRef().small);
            ImGui::PushStyleColor(ImGuiCol_Text, ui::Vec4(c.textDim));
            ImGui::TextUnformatted(progress.currentFile.c_str());
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }
        if (!progress.active) {
            ImGui::SetCursorPos(ImVec2(width - 116.0f, 116.0f));
            if (ui::Button("##closeTransfer", "完成", ImVec2(94.0f, 34.0f),
                           ButtonStyle::Secondary)) {
                m_showFileTransfer = false;
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

}  // namespace ra::client
