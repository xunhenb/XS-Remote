#pragma once

#include <cstdint>

#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include "ra/common/ComPtr.h"

#include "ra/common/Result.h"

namespace ra::client {

// Direct3D 11 设备 + DXGI flip-model swap chain。
// 只负责渲染目标生命周期；ImGui 的 DX11 后端由 ClientApp 初始化/关闭。
class Dx11Context {
public:
    Dx11Context() = default;
    ~Dx11Context();

    Dx11Context(const Dx11Context&) = delete;
    Dx11Context& operator=(const Dx11Context&) = delete;
    Dx11Context(Dx11Context&&) = delete;
    Dx11Context& operator=(Dx11Context&&) = delete;

    [[nodiscard]] common::Result<void> initialize(HWND hwnd, std::uint32_t width,
                                                  std::uint32_t height);
    [[nodiscard]] common::Result<void> resize(std::uint32_t width, std::uint32_t height);

    void beginFrame();
    [[nodiscard]] bool present();
    void shutdown() noexcept;

    [[nodiscard]] ID3D11Device* device() const noexcept { return m_device.Get(); }
    [[nodiscard]] ID3D11DeviceContext* context() const noexcept { return m_context.Get(); }
    [[nodiscard]] std::uint32_t width() const noexcept { return m_width; }
    [[nodiscard]] std::uint32_t height() const noexcept { return m_height; }
    [[nodiscard]] bool isReady() const noexcept { return m_ready; }

private:
    [[nodiscard]] common::Result<void> createDevice();
    [[nodiscard]] common::Result<void> createSwapChain(HWND hwnd);
    [[nodiscard]] common::Result<void> createRenderTarget();

    common::ComPtr<ID3D11Device> m_device;
    common::ComPtr<ID3D11DeviceContext> m_context;
    common::ComPtr<IDXGISwapChain> m_swapChain;
    common::ComPtr<ID3D11RenderTargetView> m_renderTargetView;

    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    bool m_ready = false;
};

}  // namespace ra::client
