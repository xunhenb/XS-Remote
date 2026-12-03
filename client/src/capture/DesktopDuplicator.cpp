#include "capture/DesktopDuplicator.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include "ra/common/Platform.h"
#include "ra/common/Text.h"

namespace ra::client {
namespace {

std::string outputName(const DXGI_OUTPUT_DESC& description) {
    const int length = ::WideCharToMultiByte(
        CP_UTF8, 0, description.DeviceName, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return "Monitor";
    }
    std::string name(static_cast<std::size_t>(length), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, description.DeviceName, -1, name.data(),
                          length, nullptr, nullptr);
    if (!name.empty() && name.back() == '\0') {
        name.pop_back();
    }
    return name;
}

struct MonitorEnumContext {
    std::vector<MonitorInfo>* monitors = nullptr;
};

BOOL CALLBACK monitorEnumProc(HMONITOR monitor, HDC /*dc*/, LPRECT /*rect*/,
                              LPARAM data) {
    auto* context = reinterpret_cast<MonitorEnumContext*>(data);
    if (context == nullptr || context->monitors == nullptr) {
        return TRUE;
    }
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (::GetMonitorInfoW(monitor, &info) == FALSE) {
        return TRUE;
    }
    MonitorInfo entry;
    entry.name = common::toUtf8(info.szDevice);
    entry.left = info.rcMonitor.left;
    entry.top = info.rcMonitor.top;
    entry.width = info.rcMonitor.right - info.rcMonitor.left;
    entry.height = info.rcMonitor.bottom - info.rcMonitor.top;
    entry.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    context->monitors->push_back(std::move(entry));
    return TRUE;
}

}  // namespace

DesktopDuplicator::~DesktopDuplicator() {
    reset();
}

common::Result<std::vector<MonitorInfo>> DesktopDuplicator::enumerateMonitorsGdi() {
    std::vector<MonitorInfo> monitors;
    MonitorEnumContext context{&monitors};
    if (::EnumDisplayMonitors(nullptr, nullptr, &monitorEnumProc,
                              reinterpret_cast<LPARAM>(&context)) == FALSE) {
        return common::Result<std::vector<MonitorInfo>>::failure(
            "EnumDisplayMonitors failed");
    }
    if (monitors.empty()) {
        return common::Result<std::vector<MonitorInfo>>::failure(
            "no attached monitor found");
    }
    std::sort(monitors.begin(), monitors.end(),
              [](const MonitorInfo& left, const MonitorInfo& right) {
                  if (left.left != right.left) {
                      return left.left < right.left;
                  }
                  return left.top < right.top;
              });
    for (std::size_t index = 0; index < monitors.size(); ++index) {
        monitors[index].index = static_cast<int>(index);
    }
    return monitors;
}

common::Result<std::vector<MonitorInfo>> DesktopDuplicator::enumerateMonitors() {
    if (!common::isWindows8OrGreater()) {
        return enumerateMonitorsGdi();
    }

    common::ComPtr<IDXGIFactory1> factory;
    HRESULT result = ::CreateDXGIFactory1(
        __uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf()));
    if (FAILED(result)) {
        return enumerateMonitorsGdi();
    }

    std::vector<MonitorInfo> monitors;
    for (UINT adapterIndex = 0;; ++adapterIndex) {
        common::ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(adapterIndex, adapter.GetAddressOf()) ==
            DXGI_ERROR_NOT_FOUND) {
            break;
        }
        if (!adapter) {
            continue;
        }
        for (UINT outputIndex = 0;; ++outputIndex) {
            common::ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(outputIndex, output.GetAddressOf()) ==
                DXGI_ERROR_NOT_FOUND) {
                break;
            }
            if (!output) {
                continue;
            }
            DXGI_OUTPUT_DESC description{};
            if (FAILED(output->GetDesc(&description)) || !description.AttachedToDesktop) {
                continue;
            }
            MonitorInfo info;
            info.index = static_cast<int>(monitors.size());
            info.name = outputName(description);
            info.left = description.DesktopCoordinates.left;
            info.top = description.DesktopCoordinates.top;
            info.width = description.DesktopCoordinates.right - info.left;
            info.height = description.DesktopCoordinates.bottom - info.top;
            info.primary = (description.DesktopCoordinates.left == 0 &&
                            description.DesktopCoordinates.top == 0);
            monitors.push_back(std::move(info));
        }
    }
    if (monitors.empty()) {
        return enumerateMonitorsGdi();
    }
    return monitors;
}

common::Result<void> DesktopDuplicator::initialize(int monitorIndex) {
    reset();
    char forceGdi[8]{};
    const bool useGdi = ::GetEnvironmentVariableA("RA_FORCE_GDI", forceGdi,
                                                  sizeof(forceGdi)) > 0;
    if (!useGdi && common::isWindows8OrGreater()) {
        const auto dxgi = initializeDxgi(monitorIndex);
        if (dxgi) {
            return dxgi;
        }
        spdlog::warn("DXGI desktop duplication unavailable ({}), using GDI capture",
                     dxgi.error());
    }
    return initializeGdi(monitorIndex);
}

common::Result<void> DesktopDuplicator::initializeDxgi(int monitorIndex) {
    auto monitors = enumerateMonitors();
    if (!monitors) {
        return common::Result<void>::failure(monitors.error());
    }
    if (monitorIndex < 0 ||
        monitorIndex >= static_cast<int>(monitors.value().size())) {
        return common::Result<void>::failure("monitor index out of range");
    }

    common::ComPtr<IDXGIFactory1> factory;
    HRESULT result = ::CreateDXGIFactory1(
        __uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf()));
    if (FAILED(result)) {
        return common::Result<void>::failure("CreateDXGIFactory1 failed");
    }

    int currentIndex = 0;
    common::ComPtr<IDXGIAdapter1> selectedAdapter;
    common::ComPtr<IDXGIOutput> selectedOutput;
    for (UINT adapterIndex = 0; !selectedOutput; ++adapterIndex) {
        common::ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(adapterIndex, adapter.GetAddressOf()) ==
            DXGI_ERROR_NOT_FOUND) {
            break;
        }
        for (UINT outputIndex = 0;; ++outputIndex) {
            common::ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(outputIndex, output.GetAddressOf()) ==
                DXGI_ERROR_NOT_FOUND) {
                break;
            }
            if (!output) {
                continue;
            }
            DXGI_OUTPUT_DESC description{};
            if (FAILED(output->GetDesc(&description)) ||
                !description.AttachedToDesktop) {
                continue;
            }
            if (currentIndex == monitorIndex) {
                selectedAdapter = adapter;
                selectedOutput = output;
                break;
            }
            ++currentIndex;
        }
    }
    if (!selectedAdapter || !selectedOutput) {
        return common::Result<void>::failure("cannot select monitor output");
    }

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#if defined(_DEBUG)
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    constexpr D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0,
                                             D3D_FEATURE_LEVEL_10_1,
                                             D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    result = ::D3D11CreateDevice(
        selectedAdapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels,
        static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
        m_device.GetAddressOf(), &level, m_context.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<void>::failure(fmt::format(
            "D3D11CreateDevice for capture failed: 0x{:08X}",
            static_cast<std::uint32_t>(result)));
    }

    common::ComPtr<IDXGIOutput1> output1;
    result = selectedOutput.As(&output1);
    if (FAILED(result) || !output1) {
        return common::Result<void>::failure("IDXGIOutput1 unavailable");
    }
    result = output1->DuplicateOutput(m_device.Get(), m_duplication.GetAddressOf());
    if (FAILED(result) || !m_duplication) {
        return common::Result<void>::failure(fmt::format(
            "DuplicateOutput failed: 0x{:08X}",
            static_cast<std::uint32_t>(result)));
    }

    m_mode = Mode::Dxgi;
    m_monitorIndex = monitorIndex;
    m_width = monitors.value()[monitorIndex].width;
    m_height = monitors.value()[monitorIndex].height;
    spdlog::info("desktop duplication initialized: monitor {} '{}' {}x{}",
                 monitorIndex, monitors.value()[monitorIndex].name,
                 m_width, m_height);
    return common::Result<void>{};
}

common::Result<void> DesktopDuplicator::initializeGdi(int monitorIndex) {
    auto monitors = enumerateMonitorsGdi();
    if (!monitors) {
        return common::Result<void>::failure(monitors.error());
    }
    if (monitorIndex < 0 ||
        monitorIndex >= static_cast<int>(monitors.value().size())) {
        return common::Result<void>::failure("monitor index out of range");
    }
    const auto& monitor = monitors.value()[static_cast<std::size_t>(monitorIndex)];

    m_screenDc = ::GetDC(nullptr);
    if (m_screenDc == nullptr) {
        return common::Result<void>::failure("GetDC(nullptr) failed");
    }
    m_memoryDc = ::CreateCompatibleDC(m_screenDc);
    if (m_memoryDc == nullptr) {
        resetGdi();
        return common::Result<void>::failure("CreateCompatibleDC failed");
    }

    BITMAPINFO bitmapInfo{};
    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmapInfo.bmiHeader.biWidth = monitor.width;
    bitmapInfo.bmiHeader.biHeight = -monitor.height;  // top-down
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;
    m_bitmap = ::CreateDIBSection(m_screenDc, &bitmapInfo, DIB_RGB_COLORS,
                                  &m_bits, nullptr, 0);
    if (m_bitmap == nullptr || m_bits == nullptr) {
        resetGdi();
        return common::Result<void>::failure("CreateDIBSection failed");
    }
    m_oldBitmap = static_cast<HBITMAP>(::SelectObject(m_memoryDc, m_bitmap));
    m_captureRect = RECT{monitor.left, monitor.top,
                         monitor.left + monitor.width,
                         monitor.top + monitor.height};
    m_mode = Mode::Gdi;
    m_monitorIndex = monitorIndex;
    m_width = monitor.width;
    m_height = monitor.height;
    spdlog::info("GDI desktop capture initialized: monitor {} '{}' {}x{} at ({},{})",
                 monitorIndex, monitor.name, m_width, m_height, monitor.left,
                 monitor.top);
    return common::Result<void>{};
}

common::Result<void> DesktopDuplicator::createStaging(UINT width, UINT height) {
    if (m_staging && m_stagingWidth == width && m_stagingHeight == height) {
        return common::Result<void>{};
    }
    D3D11_TEXTURE2D_DESC description{};
    description.Width = width;
    description.Height = height;
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_STAGING;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    m_staging.Reset();
    const HRESULT result = m_device->CreateTexture2D(
        &description, nullptr, m_staging.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<void>::failure(fmt::format(
            "capture staging texture failed: 0x{:08X}",
            static_cast<std::uint32_t>(result)));
    }
    m_stagingWidth = width;
    m_stagingHeight = height;
    return common::Result<void>{};
}

common::Result<void> DesktopDuplicator::capture(
    CapturedFrame& frame, int timeoutMilliseconds) {
    if (m_mode == Mode::Gdi) {
        return captureGdi(frame);
    }
    if (m_mode != Mode::Dxgi || !m_duplication) {
        return common::Result<void>::failure("desktop duplication not initialized");
    }

    DXGI_OUTDUPL_FRAME_INFO frameInfo{};
    common::ComPtr<IDXGIResource> resource;
    HRESULT result = m_duplication->AcquireNextFrame(
        static_cast<UINT>(std::max(0, timeoutMilliseconds)), &frameInfo,
        resource.GetAddressOf());
    if (result == DXGI_ERROR_WAIT_TIMEOUT) {
        return common::Result<void>::failure("timeout");
    }
    if (result == DXGI_ERROR_ACCESS_LOST) {
        return common::Result<void>::failure("access_lost");
    }
    if (FAILED(result)) {
        return common::Result<void>::failure(fmt::format(
            "AcquireNextFrame failed: 0x{:08X}",
            static_cast<std::uint32_t>(result)));
    }

    common::ComPtr<ID3D11Texture2D> texture;
    result = resource.As(&texture);
    if (FAILED(result) || !texture) {
        m_duplication->ReleaseFrame();
        return common::Result<void>::failure("acquired resource is not a texture");
    }

    D3D11_TEXTURE2D_DESC description{};
    texture->GetDesc(&description);
    auto staging = createStaging(description.Width, description.Height);
    if (!staging) {
        m_duplication->ReleaseFrame();
        return staging;
    }

    m_context->CopyResource(m_staging.Get(), texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    result = m_context->Map(m_staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(result)) {
        m_duplication->ReleaseFrame();
        return common::Result<void>::failure("capture staging map failed");
    }

    frame.width = static_cast<int>(description.Width);
    frame.height = static_cast<int>(description.Height);
    frame.monitorIndex = m_monitorIndex;
    frame.bgra.resize(static_cast<std::size_t>(frame.width) * frame.height * 4);
    const auto* source = static_cast<const std::uint8_t*>(mapped.pData);
    for (int row = 0; row < frame.height; ++row) {
        std::memcpy(frame.bgra.data() + static_cast<std::size_t>(row) * frame.width * 4,
                    source + static_cast<std::size_t>(row) * mapped.RowPitch,
                    static_cast<std::size_t>(frame.width) * 4);
    }

    m_context->Unmap(m_staging.Get(), 0);
    m_duplication->ReleaseFrame();
    return common::Result<void>{};
}

common::Result<void> DesktopDuplicator::captureGdi(CapturedFrame& frame) {
    if (m_memoryDc == nullptr || m_bits == nullptr) {
        return common::Result<void>::failure("GDI capture not initialized");
    }
    if (::BitBlt(m_memoryDc, 0, 0, m_width, m_height, m_screenDc,
                 m_captureRect.left, m_captureRect.top,
                 SRCCOPY | CAPTUREBLT) == FALSE) {
        return common::Result<void>::failure("BitBlt failed");
    }

    // GDI 不画光标，这里补上，否则远程端看不到鼠标。
    CURSORINFO cursor{};
    cursor.cbSize = sizeof(cursor);
    if (::GetCursorInfo(&cursor) != FALSE && (cursor.flags & CURSOR_SHOWING) != 0) {
        ICONINFO iconInfo{};
        if (::GetIconInfo(cursor.hCursor, &iconInfo) != FALSE) {
            const int x = cursor.ptScreenPos.x - m_captureRect.left -
                          static_cast<int>(iconInfo.xHotspot);
            const int y = cursor.ptScreenPos.y - m_captureRect.top -
                          static_cast<int>(iconInfo.yHotspot);
            ::DrawIconEx(m_memoryDc, x, y, cursor.hCursor, 0, 0, 0, nullptr,
                         DI_NORMAL);
            if (iconInfo.hbmMask != nullptr) {
                ::DeleteObject(iconInfo.hbmMask);
            }
            if (iconInfo.hbmColor != nullptr) {
                ::DeleteObject(iconInfo.hbmColor);
            }
        }
    }

    frame.width = m_width;
    frame.height = m_height;
    frame.monitorIndex = m_monitorIndex;
    frame.bgra.resize(static_cast<std::size_t>(m_width) * m_height * 4);
    const auto* source = static_cast<const std::uint8_t*>(m_bits);
    const std::size_t rowBytes = static_cast<std::size_t>(m_width) * 4;
    for (int row = 0; row < m_height; ++row) {
        std::uint8_t* destination =
            frame.bgra.data() + static_cast<std::size_t>(row) * rowBytes;
        std::memcpy(destination, source + static_cast<std::size_t>(row) * rowBytes,
                    rowBytes);
        // GDI 的 32bpp DIB 不写 alpha，补成不透明，避免纹理全透明。
        for (int column = 0; column < m_width; ++column) {
            destination[static_cast<std::size_t>(column) * 4 + 3] = 255;
        }
    }
    return common::Result<void>{};
}

void DesktopDuplicator::resetGdi() noexcept {
    if (m_memoryDc != nullptr && m_oldBitmap != nullptr) {
        ::SelectObject(m_memoryDc, m_oldBitmap);
        m_oldBitmap = nullptr;
    }
    if (m_bitmap != nullptr) {
        ::DeleteObject(m_bitmap);
        m_bitmap = nullptr;
    }
    if (m_memoryDc != nullptr) {
        ::DeleteDC(m_memoryDc);
        m_memoryDc = nullptr;
    }
    if (m_screenDc != nullptr) {
        ::ReleaseDC(nullptr, m_screenDc);
        m_screenDc = nullptr;
    }
    m_bits = nullptr;
}

void DesktopDuplicator::reset() noexcept {
    resetGdi();
    m_staging.Reset();
    m_duplication.Reset();
    if (m_context) {
        m_context->ClearState();
        m_context->Flush();
    }
    m_context.Reset();
    m_device.Reset();
    m_mode = Mode::None;
    m_width = 0;
    m_height = 0;
    m_stagingWidth = 0;
    m_stagingHeight = 0;
}

}  // namespace ra::client
