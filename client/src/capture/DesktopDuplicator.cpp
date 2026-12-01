#include "capture/DesktopDuplicator.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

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
    name.pop_back();
    return name;
}

}  // namespace

DesktopDuplicator::~DesktopDuplicator() {
    reset();
}

common::Result<std::vector<MonitorInfo>> DesktopDuplicator::enumerateMonitors() {
    common::ComPtr<IDXGIFactory1> factory;
    HRESULT result = ::CreateDXGIFactory1(
        __uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf()));
    if (FAILED(result)) {
        return common::Result<std::vector<MonitorInfo>>::failure(fmt::format(
            "CreateDXGIFactory1 failed: 0x{:08X}",
            static_cast<std::uint32_t>(result)));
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
        return common::Result<std::vector<MonitorInfo>>::failure(
            "no attached monitor found");
    }
    return monitors;
}

common::Result<void> DesktopDuplicator::initialize(int monitorIndex) {
    reset();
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

    m_monitorIndex = monitorIndex;
    m_width = monitors.value()[monitorIndex].width;
    m_height = monitors.value()[monitorIndex].height;
    spdlog::info("desktop duplication initialized: monitor {} '{}' {}x{}",
                 monitorIndex, monitors.value()[monitorIndex].name,
                 m_width, m_height);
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
    if (!m_duplication) {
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

void DesktopDuplicator::reset() noexcept {
    m_staging.Reset();
    m_duplication.Reset();
    if (m_context) {
        m_context->ClearState();
        m_context->Flush();
    }
    m_context.Reset();
    m_device.Reset();
    m_width = 0;
    m_height = 0;
    m_stagingWidth = 0;
    m_stagingHeight = 0;
}

}  // namespace ra::client
