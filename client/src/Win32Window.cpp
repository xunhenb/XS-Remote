#include "ra/client/Win32Window.h"

#include <algorithm>
#include <string>
#include <system_error>

#include <dwmapi.h>
#include <imgui.h>
#include <imgui_impl_win32.h>
#include <spdlog/fmt/fmt.h>

// ImGui 1.93 的 imgui_impl_win32.h 把该声明放在 #if 0 中，要求使用方自行前置声明。
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace ra::client {
namespace {

constexpr wchar_t kWindowClassName[] = L"RemoteAssistClientWindowClass";
constexpr DWORD kMinimumWindowWidth = 900;
constexpr DWORD kMinimumWindowHeight = 600;
// Windows 10/11 的 DWMWA_USE_IMMERSIVE_DARK_MODE，避免依赖较新的 SDK 枚举名。
constexpr DWORD kDwmUseImmersiveDarkMode = 20;

std::string lastErrorText() {
    const DWORD code = ::GetLastError();
    return std::system_category().message(static_cast<int>(code));
}

}  // namespace

Win32Window::~Win32Window() {
    if (m_hwnd != nullptr && ::IsWindow(m_hwnd) != FALSE) {
        ::DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
}

common::Result<void> Win32Window::create(
    HINSTANCE instance, int width, int height, std::wstring_view title) {
    if (m_hwnd != nullptr) {
        return common::Result<void>::failure("window has already been created");
    }

    m_instance = instance;

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    windowClass.lpfnWndProc = &Win32Window::windowProc;
    windowClass.hInstance = instance;
    windowClass.hIcon = ::LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = nullptr;
    windowClass.lpszClassName = kWindowClassName;
    windowClass.hIconSm = windowClass.hIcon;

    if (::RegisterClassExW(&windowClass) == 0) {
        const DWORD error = ::GetLastError();
        if (error != ERROR_CLASS_ALREADY_EXISTS) {
            return common::Result<void>::failure(
                fmt::format("RegisterClassExW failed: {}", lastErrorText()));
        }
    }

    const DWORD style = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX |
                        WS_MAXIMIZEBOX | WS_SYSMENU;
    RECT rectangle{0, 0, width, height};
    if (::AdjustWindowRectEx(&rectangle, style, FALSE, 0) == FALSE) {
        return common::Result<void>::failure(
            fmt::format("AdjustWindowRectEx failed: {}", lastErrorText()));
    }

    const int windowWidth = rectangle.right - rectangle.left;
    const int windowHeight = rectangle.bottom - rectangle.top;
    const int screenWidth = ::GetSystemMetrics(SM_CXSCREEN);
    const int screenHeight = ::GetSystemMetrics(SM_CYSCREEN);
    const int positionX = std::max(0, (screenWidth - windowWidth) / 2);
    const int positionY = std::max(0, (screenHeight - windowHeight) / 2);

    const std::wstring titleCopy(title.data(), title.size());
    m_hwnd = ::CreateWindowExW(
        0, kWindowClassName, titleCopy.c_str(), style, positionX, positionY, windowWidth,
        windowHeight, nullptr, nullptr, instance, this);

    if (m_hwnd == nullptr) {
        return common::Result<void>::failure(
            fmt::format("CreateWindowExW failed: {}", lastErrorText()));
    }

    // 让系统标题栏在深色主题下保持一致的观感；失败不影响功能。
    const BOOL darkMode = TRUE;
    ::DwmSetWindowAttribute(
        m_hwnd, kDwmUseImmersiveDarkMode, &darkMode, sizeof(darkMode));

    return common::Result<void>{};
}

void Win32Window::show(int showCommand) {
    if (m_hwnd == nullptr) {
        return;
    }
    ::ShowWindow(m_hwnd, SW_SHOWMAXIMIZED);
    (void)showCommand;
    ::UpdateWindow(m_hwnd);
}

void Win32Window::hide() {
    if (m_hwnd != nullptr) {
        ::ShowWindow(m_hwnd, SW_HIDE);
    }
}

void Win32Window::showWindow() {
    if (m_hwnd != nullptr) {
        // SW_RESTORE 会回到最小化/最大化之前的状态，托盘唤起时不会强迫全屏。
        ::ShowWindow(m_hwnd, SW_RESTORE);
        ::SetForegroundWindow(m_hwnd);
    }
}

void Win32Window::minimize() {
    if (m_hwnd != nullptr) {
        ::ShowWindow(m_hwnd, SW_MINIMIZE);
    }
}

void Win32Window::hideToTray() {
    if (m_hwnd != nullptr) {
        ::ShowWindow(m_hwnd, SW_HIDE);
    }
}

void Win32Window::maximize() {
    if (m_hwnd != nullptr) {
        ::ShowWindow(m_hwnd, SW_MAXIMIZE);
    }
}

void Win32Window::restore() {
    if (m_hwnd != nullptr) {
        ::ShowWindow(m_hwnd, SW_RESTORE);
    }
}

void Win32Window::toggleMaximize() {
    if (m_hwnd == nullptr) {
        return;
    }
    if (::IsZoomed(m_hwnd) != FALSE) {
        ::ShowWindow(m_hwnd, SW_RESTORE);
    } else {
        ::ShowWindow(m_hwnd, SW_MAXIMIZE);
    }
}

bool Win32Window::maximized() const noexcept {
    return m_hwnd != nullptr && ::IsZoomed(m_hwnd) != FALSE;
}

void Win32Window::startDrag() {
    if (m_hwnd != nullptr) {
        ::ReleaseCapture();
        ::SendMessageW(m_hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    }
}

void Win32Window::requestClose() {
    if (m_hwnd != nullptr) {
        ::PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
    }
}

void Win32Window::close() {
    if (m_hwnd != nullptr) {
        ::DestroyWindow(m_hwnd);
    }
}

void Win32Window::setMessageHook(
    std::function<bool(HWND, UINT, WPARAM, LPARAM)> hook) {
    m_messageHook = std::move(hook);
}

bool Win32Window::pumpMessages() {
    if (m_closed) {
        return false;
    }

    MSG message{};
    while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != FALSE) {
        if (message.message == WM_QUIT) {
            m_closed = true;
            return false;
        }
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
    }
    return !m_closed;
}

std::pair<int, int> Win32Window::clientSize() const noexcept {
    RECT rectangle{};
    if (m_hwnd == nullptr || ::GetClientRect(m_hwnd, &rectangle) == FALSE) {
        return {0, 0};
    }
    return {
        std::max(0, static_cast<int>(rectangle.right - rectangle.left)),
        std::max(0, static_cast<int>(rectangle.bottom - rectangle.top)),
    };
}

LRESULT CALLBACK Win32Window::windowProc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* createStruct = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        ::SetWindowLongPtrW(
            hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(createStruct->lpCreateParams));
    }

    auto* self = reinterpret_cast<Win32Window*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self != nullptr) {
        return self->handleMessage(hwnd, message, wParam, lParam);
    }
    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT Win32Window::handleMessage(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    // ImGui 在窗口创建后才初始化；初始化前仍由 DefWindowProc 处理系统消息。
    if (ImGui::GetCurrentContext() != nullptr) {
        if (ImGui_ImplWin32_WndProcHandler(hwnd, message, wParam, lParam)) {
            return 0;
        }
    }
    if (m_messageHook && m_messageHook(hwnd, message, wParam, lParam)) {
        return 0;
    }

    switch (message) {
        case WM_CLOSE:
            ::DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            m_closed = true;
            ::PostQuitMessage(0);
            return 0;

        case WM_NCDESTROY:
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            m_hwnd = nullptr;
            return ::DefWindowProcW(hwnd, message, wParam, lParam);

        case WM_SIZE:
            m_minimized = wParam == SIZE_MINIMIZED;
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT paint{};
            ::BeginPaint(hwnd, &paint);
            ::EndPaint(hwnd, &paint);
            return 0;
        }

        case WM_DPICHANGED: {
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested != nullptr) {
                ::SetWindowPos(
                    hwnd, nullptr, suggested->left, suggested->top,
                    suggested->right - suggested->left,
                    suggested->bottom - suggested->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return 0;
        }

        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            info->ptMinTrackSize.x = kMinimumWindowWidth;
            info->ptMinTrackSize.y = kMinimumWindowHeight;
            return 0;
        }

        default:
            return ::DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

}  // namespace ra::client
