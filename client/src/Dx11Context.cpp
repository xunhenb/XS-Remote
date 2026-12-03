#include "ra/client/Dx11Context.h"

#include <cstdint>
#include <iterator>
#include <string>

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include "ra/common/Platform.h"
#include <spdlog/spdlog.h>

namespace ra::client {
namespace {

std::string hresultText(HRESULT result) {
    return fmt::format(
        "HRESULT 0x{:08X}", static_cast<std::uint32_t>(result));
}

}  // namespace

Dx11Context::~Dx11Context() {
    shutdown();
}

common::Result<void> Dx11Context::initialize(
    HWND hwnd, std::uint32_t width, std::uint32_t height) {
    shutdown();
    if (hwnd == nullptr) {
        return common::Result<void>::failure("D3D11 initialize received a null HWND");
    }
    if (width == 0 || height == 0) {
        return common::Result<void>::failure("D3D11 initialize received a zero-sized window");
    }

    m_width = width;
    m_height = height;

    auto result = createDevice();
    if (!result) {
        return result;
    }

    result = createSwapChain(hwnd);
    if (!result) {
        shutdown();
        return result;
    }

    result = createRenderTarget();
    if (!result) {
        shutdown();
        return result;
    }

    m_ready = true;
    spdlog::info("D3D11 initialized: {}x{}", m_width, m_height);
    return common::Result<void>{};
}

common::Result<void> Dx11Context::createDevice() {
    UINT createFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#if defined(_DEBUG)
    createFlags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

    constexpr D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };

    auto tryCreate = [&](D3D_DRIVER_TYPE driverType, UINT flags,
                         D3D_FEATURE_LEVEL& featureLevel) -> HRESULT {
        m_device.Reset();
        m_context.Reset();
        return ::D3D11CreateDevice(
            nullptr, driverType, nullptr, flags, featureLevels,
            static_cast<UINT>(std::size(featureLevels)), D3D11_SDK_VERSION,
            m_device.GetAddressOf(), &featureLevel, m_context.GetAddressOf());
    };

    D3D_FEATURE_LEVEL featureLevel = D3D_FEATURE_LEVEL_11_0;
    HRESULT result = tryCreate(D3D_DRIVER_TYPE_HARDWARE, createFlags, featureLevel);

#if defined(_DEBUG)
    if (FAILED(result) && (createFlags & D3D11_CREATE_DEVICE_DEBUG) != 0) {
        spdlog::warn("D3D11 debug layer unavailable, retrying without it: {}",
                     hresultText(result));
        createFlags &= ~D3D11_CREATE_DEVICE_DEBUG;
        result = tryCreate(D3D_DRIVER_TYPE_HARDWARE, createFlags, featureLevel);
    }
#endif

    if (FAILED(result)) {
        spdlog::warn("hardware D3D11 device failed ({}), falling back to WARP",
                     hresultText(result));
        result = tryCreate(D3D_DRIVER_TYPE_WARP, createFlags, featureLevel);
    }

    if (FAILED(result) || m_device == nullptr || m_context == nullptr) {
        return common::Result<void>::failure(
            "D3D11CreateDevice failed: " + hresultText(result));
    }

    spdlog::debug("D3D11 feature level: 0x{:X}", static_cast<unsigned>(featureLevel));
    return common::Result<void>{};
}

common::Result<void> Dx11Context::createSwapChain(HWND hwnd) {
    common::ComPtr<IDXGIDevice> dxgiDevice;
    HRESULT result = m_device.As(&dxgiDevice);
    if (FAILED(result) || dxgiDevice == nullptr) {
        return common::Result<void>::failure(
            "ID3D11Device::QueryInterface(IDXGIDevice) failed: " + hresultText(result));
    }

    common::ComPtr<IDXGIAdapter> adapter;
    result = dxgiDevice->GetAdapter(adapter.GetAddressOf());
    if (FAILED(result) || adapter == nullptr) {
        return common::Result<void>::failure(
            "IDXGIDevice::GetAdapter failed: " + hresultText(result));
    }

    common::ComPtr<IDXGIFactory2> factory;
    result = adapter->GetParent(
        __uuidof(IDXGIFactory2), reinterpret_cast<void**>(factory.GetAddressOf()));
    if (FAILED(result) || factory == nullptr) {
        return common::Result<void>::failure(
            "IDXGIAdapter::GetParent(IDXGIFactory2) failed: " + hresultText(result));
    }

    // Win8+ 优先 flip-model；Win7 只支持老式 DISCARD 交换链。
    if (common::isWindows8OrGreater()) {
        DXGI_SWAP_CHAIN_DESC1 description{};
        description.Width = m_width;
        description.Height = m_height;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.Stereo = FALSE;
        description.SampleDesc.Count = 1;
        description.SampleDesc.Quality = 0;
        description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        description.BufferCount = 2;
        description.Scaling = DXGI_SCALING_STRETCH;
        description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        description.Flags = 0;

        common::ComPtr<IDXGISwapChain1> chain;
        result = factory->CreateSwapChainForHwnd(
            m_device.Get(), hwnd, &description, nullptr, nullptr,
            chain.GetAddressOf());
        if (SUCCEEDED(result) && chain) {
            m_swapChain.Attach(chain.Detach());
        } else {
            spdlog::warn("flip-model swap chain failed (0x{:08X}), using Win7 path",
                         static_cast<std::uint32_t>(result));
        }
    }

    if (!m_swapChain) {
        DXGI_SWAP_CHAIN_DESC description{};
        description.BufferCount = 1;
        description.BufferDesc.Width = m_width;
        description.BufferDesc.Height = m_height;
        description.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.BufferDesc.RefreshRate.Numerator = 60;
        description.BufferDesc.RefreshRate.Denominator = 1;
        description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        description.OutputWindow = hwnd;
        description.SampleDesc.Count = 1;
        description.Windowed = TRUE;
        description.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        common::ComPtr<IDXGISwapChain> chain;
        result = factory->CreateSwapChain(m_device.Get(), &description,
                                          chain.GetAddressOf());
        if (FAILED(result) || !chain) {
            return common::Result<void>::failure(
                "CreateSwapChain failed: " + hresultText(result));
        }
        m_swapChain = chain;
    }

    // Alt+Enter 由我们自己控制，避免 DXGI 私自切换全屏。
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    return common::Result<void>{};
}

common::Result<void> Dx11Context::createRenderTarget() {
    common::ComPtr<ID3D11Texture2D> backBuffer;
    HRESULT result = m_swapChain->GetBuffer(
        0, __uuidof(ID3D11Texture2D),
        reinterpret_cast<void**>(backBuffer.GetAddressOf()));
    if (FAILED(result) || backBuffer == nullptr) {
        return common::Result<void>::failure(
            "IDXGISwapChain::GetBuffer failed: " + hresultText(result));
    }

    result = m_device->CreateRenderTargetView(
        backBuffer.Get(), nullptr, m_renderTargetView.GetAddressOf());
    if (FAILED(result) || m_renderTargetView == nullptr) {
        return common::Result<void>::failure(
            "ID3D11Device::CreateRenderTargetView failed: " + hresultText(result));
    }

    return common::Result<void>{};
}

common::Result<void> Dx11Context::resize(std::uint32_t width, std::uint32_t height) {
    if (!m_ready || m_swapChain == nullptr || m_context == nullptr) {
        return common::Result<void>::failure("D3D11 resize requested before initialization");
    }
    if (width == 0 || height == 0) {
        return common::Result<void>::failure("D3D11 resize received a zero-sized window");
    }
    if (width == m_width && height == m_height) {
        return common::Result<void>{};
    }

    m_context->OMSetRenderTargets(0, nullptr, nullptr);
    m_context->Flush();
    m_renderTargetView.Reset();

    const HRESULT result = m_swapChain->ResizeBuffers(
        0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(result)) {
        m_ready = false;
        return common::Result<void>::failure(
            "IDXGISwapChain::ResizeBuffers failed: " + hresultText(result));
    }

    m_width = width;
    m_height = height;

    auto renderTargetResult = createRenderTarget();
    if (!renderTargetResult) {
        m_ready = false;
        return renderTargetResult;
    }

    spdlog::debug("D3D11 swap chain resized: {}x{}", m_width, m_height);
    return common::Result<void>{};
}

void Dx11Context::beginFrame() {
    if (!m_ready || m_context == nullptr || m_renderTargetView == nullptr) {
        return;
    }

    constexpr float clearColor[4] = {0.027f, 0.035f, 0.051f, 1.0f};
    ID3D11RenderTargetView* renderTarget = m_renderTargetView.Get();
    m_context->OMSetRenderTargets(1, &renderTarget, nullptr);
    m_context->ClearRenderTargetView(renderTarget, clearColor);

    D3D11_VIEWPORT viewport{};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = static_cast<float>(m_width);
    viewport.Height = static_cast<float>(m_height);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    m_context->RSSetViewports(1, &viewport);
}

bool Dx11Context::present() {
    if (!m_ready || m_swapChain == nullptr) {
        return false;
    }

    const HRESULT result = m_swapChain->Present(1, 0);
    if (result == DXGI_ERROR_DEVICE_REMOVED || result == DXGI_ERROR_DEVICE_RESET) {
        spdlog::error("DXGI device lost while presenting: {}", hresultText(result));
        m_ready = false;
        return false;
    }
    if (FAILED(result)) {
        spdlog::warn("IDXGISwapChain::Present failed: {}", hresultText(result));
        return false;
    }
    return true;
}

void Dx11Context::shutdown() noexcept {
    if (m_context != nullptr) {
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
        m_context->ClearState();
        m_context->Flush();
    }

    m_renderTargetView.Reset();
    m_swapChain.Reset();
    m_context.Reset();
    m_device.Reset();
    m_width = 0;
    m_height = 0;
    m_ready = false;
}

}  // namespace ra::client
