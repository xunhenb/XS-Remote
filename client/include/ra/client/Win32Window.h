#pragma once

#include <functional>
#include <string_view>
#include <utility>

#include <Windows.h>

#include "ra/common/Result.h"

namespace ra::client {

// 原生 Win32 窗口，RAII 管理 HWND 生命周期，并把消息转发给 ImGui 后端。
class Win32Window {
public:
    Win32Window() = default;
    ~Win32Window();

    Win32Window(const Win32Window&) = delete;
    Win32Window& operator=(const Win32Window&) = delete;
    Win32Window(Win32Window&&) = delete;
    Win32Window& operator=(Win32Window&&) = delete;

    [[nodiscard]] common::Result<void> create(
        HINSTANCE instance, int width, int height, std::wstring_view title);
    void show(int showCommand);
    void hide();
    void showWindow();
    void minimize();        // 最小化到任务栏
    void hideToTray();      // 隐藏到托盘
    void maximize();
    void restore();
    void toggleMaximize();
    [[nodiscard]] bool maximized() const noexcept;
    void startDrag();
    void requestClose();
    void close();
    void setMessageHook(
        std::function<bool(HWND, UINT, WPARAM, LPARAM)> hook);

    // 处理线程消息；收到 WM_QUIT 或窗口已销毁时返回 false。
    [[nodiscard]] bool pumpMessages();

    [[nodiscard]] HWND handle() const noexcept { return m_hwnd; }
    [[nodiscard]] bool closed() const noexcept { return m_closed; }
    // 直接问系统，避免 WM_SIZE 丢失后 m_minimized 一直停在 true 导致不再渲染。
    [[nodiscard]] bool minimized() const noexcept {
        return m_hwnd != nullptr && ::IsIconic(m_hwnd) != FALSE;
    }
    [[nodiscard]] std::pair<int, int> clientSize() const noexcept;

private:
    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    HINSTANCE m_instance = nullptr;
    HWND m_hwnd = nullptr;
    bool m_closed = false;
    bool m_minimized = false;
    std::function<bool(HWND, UINT, WPARAM, LPARAM)> m_messageHook;
};

}  // namespace ra::client
