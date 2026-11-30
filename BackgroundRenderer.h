#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include <Windows.h>
#include <d3d11.h>
#include <imgui.h>

#include "ra/common/ComPtr.h"
#include "ra/common/Result.h"

namespace ra::client {

// 背景图 + 两 Pass 可分离高斯模糊。非 UI 线程安全，只在渲染线程使用。
class BackgroundRenderer {
public:
    BackgroundRenderer() = default;
    ~BackgroundRenderer() = default;

    BackgroundRenderer(const BackgroundRenderer&) = delete;
    BackgroundRenderer& operator=(const BackgroundRenderer&) = delete;

    [[nodiscard]] common::Result<void> initialize(
        ID3D11Device* device, ID3D11DeviceContext* context);
    [[nodiscard]] common::Result<void> update(
        const std::filesystem::path& imagePath, float blurRadius);

    [[nodiscard]] ImTextureID textureId() const noexcept;
    [[nodiscard]] bool valid() const noexcept { return m_sourceSrv != nullptr; }

private:
    [[nodiscard]] common::Result<void> createShaders();
    [[nodiscard]] common::Result<void> loadImage(const std::filesystem::path& path);
    [[nodiscard]] common::Result<void> ensureTargets(int width, int height);
    void renderPass(
        ID3D11ShaderResourceView* source, ID3D11RenderTargetView* target,
        float texelX, float texelY, float radius);

    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;

    common::ComPtr<ID3D11VertexShader> m_vertexShader;
    common::ComPtr<ID3D11PixelShader> m_pixelShader;
    common::ComPtr<ID3D11Buffer> m_parameters;
    common::ComPtr<ID3D11SamplerState> m_sampler;
    common::ComPtr<ID3D11RasterizerState> m_rasterizer;
    common::ComPtr<ID3D11Texture2D> m_sourceTexture;
    common::ComPtr<ID3D11ShaderResourceView> m_sourceSrv;
    common::ComPtr<ID3D11Texture2D> m_tempTexture;
    common::ComPtr<ID3D11RenderTargetView> m_tempRtv;
    common::ComPtr<ID3D11ShaderResourceView> m_tempSrv;
    common::ComPtr<ID3D11Texture2D> m_outputTexture;
    common::ComPtr<ID3D11RenderTargetView> m_outputRtv;
    common::ComPtr<ID3D11ShaderResourceView> m_outputSrv;

    std::string m_loadedPath;
    float m_loadedRadius = -1.0f;
    int m_width = 0;
    int m_height = 0;
    bool m_blurred = false;
};

}  // namespace ra::client
