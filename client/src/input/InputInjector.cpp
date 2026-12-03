#include "input/InputInjector.h"

#include <algorithm>
#include <cstdint>

namespace ra::client {
namespace {

void sendMouse(DWORD flags, LONG dx, LONG dy, DWORD data) {
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = dx;
    input.mi.dy = dy;
    input.mi.mouseData = data;
    input.mi.dwFlags = flags;
    ::SendInput(1, &input, sizeof(input));
}

bool isExtendedKey(std::uint32_t key) {
    switch (key) {
        case VK_INSERT:
        case VK_DELETE:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
        case VK_RCONTROL:
        case VK_RMENU:
        case VK_NUMLOCK:
        case VK_DIVIDE:
            return true;
        default:
            return false;
    }
}

}  // namespace

InputInjector::InputInjector() {
    refreshMonitors();
}

BOOL CALLBACK InputInjector::monitorCallback(
    HMONITOR monitor, HDC /*dc*/, LPRECT /*rect*/, LPARAM data) {
    auto* injector = reinterpret_cast<InputInjector*>(data);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (::GetMonitorInfoW(monitor, &info) != FALSE) {
        injector->m_monitors.push_back(MonitorRect{info.rcMonitor});
    }
    return TRUE;
}

void InputInjector::refreshMonitors() {
    m_monitors.clear();
    ::EnumDisplayMonitors(
        nullptr, nullptr, &InputInjector::monitorCallback,
        reinterpret_cast<LPARAM>(this));
    std::sort(m_monitors.begin(), m_monitors.end(),
              [](const MonitorRect& left, const MonitorRect& right) {
                  if (left.rect.left != right.rect.left) {
                      return left.rect.left < right.rect.left;
                  }
                  return left.rect.top < right.rect.top;
              });
    if (m_monitors.empty()) {
        m_monitors.push_back(MonitorRect{});
    }
}

void InputInjector::setMonitor(int index) {
    if (m_monitors.empty()) {
        refreshMonitors();
    }
    m_monitor = std::clamp(index, 0, static_cast<int>(m_monitors.size()) - 1);
}

void InputInjector::mouseMoveAbsolute(
    std::int32_t normalizedX, std::int32_t normalizedY) {
    if (m_monitors.empty()) {
        refreshMonitors();
    }
    const RECT monitor = m_monitors[static_cast<std::size_t>(m_monitor)].rect;
    const int monitorWidth = std::max(1L, monitor.right - monitor.left);
    const int monitorHeight = std::max(1L, monitor.bottom - monitor.top);
    const int x = monitor.left +
                  static_cast<int>((normalizedX / 65535.0) * (monitorWidth - 1));
    const int y = monitor.top +
                  static_cast<int>((normalizedY / 65535.0) * (monitorHeight - 1));

    const int virtualLeft = ::GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int virtualTop = ::GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int virtualWidth = std::max(1, ::GetSystemMetrics(SM_CXVIRTUALSCREEN));
    const int virtualHeight = std::max(1, ::GetSystemMetrics(SM_CYVIRTUALSCREEN));
    const LONG absoluteX = static_cast<LONG>(
        ((x - virtualLeft) * 65535LL) / std::max(1, virtualWidth - 1));
    const LONG absoluteY = static_cast<LONG>(
        ((y - virtualTop) * 65535LL) / std::max(1, virtualHeight - 1));
    sendMouse(
        MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK,
        absoluteX, absoluteY, 0);
}

void InputInjector::mouseButton(std::uint8_t button, bool down) {
    DWORD flags = 0;
    if (button == kMouseButtonLeft) {
        flags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    } else if (button == kMouseButtonRight) {
        flags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
    } else if (button == kMouseButtonMiddle) {
        flags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
    }
    if (flags != 0) {
        sendMouse(flags, 0, 0, 0);
    }
}

void InputInjector::mouseWheel(std::int32_t delta) {
    sendMouse(MOUSEEVENTF_WHEEL, 0, 0, static_cast<DWORD>(delta));
}

void InputInjector::key(std::uint32_t virtualKey, bool down) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = static_cast<WORD>(virtualKey);
    input.ki.wScan = static_cast<WORD>(::MapVirtualKeyW(virtualKey, MAPVK_VK_TO_VSC));
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    if (isExtendedKey(virtualKey)) {
        input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    }
    ::SendInput(1, &input, sizeof(input));
}

void InputInjector::apply(const InputEvent& event) {
    switch (event.type) {
        case InputEventType::MouseMove:
            mouseMoveAbsolute(event.x, event.y);
            break;
        case InputEventType::MouseButton:
            mouseButton(static_cast<std::uint8_t>(event.data),
                        (event.flags & 1) != 0);
            break;
        case InputEventType::MouseWheel:
            mouseWheel(event.data);
            break;
        case InputEventType::Key:
            key(static_cast<std::uint32_t>(event.data), (event.flags & 1) != 0);
            break;
        case InputEventType::MonitorSelect:
            setMonitor(event.data);
            break;
        case InputEventType::VideoConfig:
        case InputEventType::ReceiverReport:
            break;
    }
}

}  // namespace ra::client
