#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>

#include "ra/common/ComPtr.h"
#include "ra/common/Result.h"

namespace ra::client {

struct MonitorInfo {
    int index = 0;
    std::string name;
    int width = 0;
    int height = 0;
    int left = 0;
    int top = 0;
    bool primary = false;
};

struct CapturedFrame {
    int width = 0;
    int height = 0;
    int monitorIndex = 0;
    std::vector<std::uint8_t> bgra;
};

// 桌面采集：Win8+ 用 DXGI Desktop Duplication；Win7 自动退回 GDI BitBlt。
class DesktopDuplicator {
public:
    DesktopDuplicator() = default;
    ~DesktopDuplicator();

    DesktopDuplicator(const DesktopDuplicator&) = delete;
    DesktopDuplicator& operator=(const DesktopDuplicator&) = delete;

    [[nodiscard]] static common::Result<std::vector<MonitorInfo>> enumerateMonitors();

    [[nodiscard]] common::Result<void> initialize(int monitorIndex);
    [[nodiscard]] common::Result<void> capture(
        CapturedFrame& frame, int timeoutMilliseconds);
    void reset() noexcept;

    [[nodiscard]] int monitorIndex() const noexcept { return m_monitorIndex; }
    [[nodiscard]] int width() const noexcept { return m_width; }
    [[nodiscard]] int height() const noexcept { return m_height; }
    [[nodiscard]] bool usingGdi() const noexcept { return m_mode == Mode::Gdi; }

private:
    enum class Mode { None, Dxgi, Gdi };

    [[nodiscard]] common::Result<void> initializeDxgi(int monitorIndex);
    [[nodiscard]] common::Result<void> initializeGdi(int monitorIndex);
    [[nodiscard]] common::Result<void> createStaging(UINT width, UINT height);
    [[nodiscard]] common::Result<void> captureGdi(CapturedFrame& frame);
    void resetGdi() noexcept;
    [[nodiscard]] static common::Result<std::vector<MonitorInfo>> enumerateMonitorsGdi();

    Mode m_mode = Mode::None;

    common::ComPtr<ID3D11Device> m_device;
    common::ComPtr<ID3D11DeviceContext> m_context;
    common::ComPtr<IDXGIOutputDuplication> m_duplication;
    common::ComPtr<ID3D11Texture2D> m_staging;

    HDC m_screenDc = nullptr;
    HDC m_memoryDc = nullptr;
    HBITMAP m_bitmap = nullptr;
    HBITMAP m_oldBitmap = nullptr;
    void* m_bits = nullptr;
    RECT m_captureRect{};

    int m_monitorIndex = 0;
    int m_width = 0;
    int m_height = 0;
    UINT m_stagingWidth = 0;
    UINT m_stagingHeight = 0;
};

}  // namespace ra::client
