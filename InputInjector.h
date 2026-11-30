#pragma once

#include <cstdint>
#include <vector>

#include <Windows.h>

#include "input/InputCodec.h"

namespace ra::client {

class InputInjector {
public:
    InputInjector();

    void setMonitor(int index);
    void mouseMoveAbsolute(std::int32_t normalizedX, std::int32_t normalizedY);
    void mouseButton(std::uint8_t button, bool down);
    void mouseWheel(std::int32_t delta);
    void key(std::uint32_t virtualKey, bool down);
    void apply(const InputEvent& event);

    [[nodiscard]] int monitorCount() const noexcept {
        return static_cast<int>(m_monitors.size());
    }

private:
    struct MonitorRect {
        RECT rect{};
    };

    static BOOL CALLBACK monitorCallback(HMONITOR monitor, HDC dc, LPRECT rect, LPARAM data);
    void refreshMonitors();

    std::vector<MonitorRect> m_monitors;
    int m_monitor = 0;
};

}  // namespace ra::client
