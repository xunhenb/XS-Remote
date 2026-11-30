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

private:
    [[nodiscard]] common::Result<void> createStaging(UINT width, UINT height);

    common::ComPtr<ID3D11Device> m_device;
    common::ComPtr<ID3D11DeviceContext> m_context;
    common::ComPtr<IDXGIOutputDuplication> m_duplication;
    common::ComPtr<ID3D11Texture2D> m_staging;

    int m_monitorIndex = 0;
    int m_width = 0;
    int m_height = 0;
    UINT m_stagingWidth = 0;
    UINT m_stagingHeight = 0;
};

}  // namespace ra::client
