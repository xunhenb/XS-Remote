#include "ui/BackgroundRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <d3dcompiler.h>
#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include "codec/JpegCodec.h"

namespace ra::client {
namespace {

constexpr const char* kVertexShader = R"(
struct VSOut {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};
VSOut main(uint id : SV_VertexID) {
    float2 positions[3] = { float2(-1.0, -1.0), float2(3.0, -1.0), float2(-1.0, 3.0) };
    float2 uvs[3] = { float2(0.0, 1.0), float2(2.0, 1.0), float2(0.0, -1.0) };
    VSOut output;
    output.position = float4(positions[id], 0.0, 1.0);
    output.uv = uvs[id];
    return output;
}
)";

constexpr const char* kPixelShader = R"(
cbuffer Parameters : register(b0) {
    float2 texelSize;
    float radius;
    float padding;
};
Texture2D backgroundTexture : register(t0);
SamplerState backgroundSampler : register(s0);

struct VSOut {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(VSOut input) : SV_Target {
    static const float weights[5] = {
        0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216
    };
    float2 stepSize = texelSize * max(radius / 4.0, 0.001);
    float4 color = backgroundTexture.Sample(backgroundSampler, input.uv) * weights[0];
    [unroll]
    for (int index = 1; index < 5; ++index) {
        float2 offset = stepSize * (float)index;
        color += backgroundTexture.Sample(backgroundSampler, input.uv + offset) * weights[index];
        color += backgroundTexture.Sample(backgroundSampler, input.uv - offset) * weights[index];
    }
    return color;
}
)";

}  // namespace

common::Result<void> BackgroundRenderer::initialize(
    ID3D11Device* device, ID3D11DeviceContext* context) {
    if (device == nullptr || context == nullptr) {
        return common::Result<void>::failure("background renderer requires D3D11 device");
    }
    m_device = device;
    m_context = context;
    return createShaders();
}

common::Result<void> BackgroundRenderer::createShaders() {
    if (m_vertexShader && m_pixelShader) {
        return common::Result<void>{};
    }

    common::ComPtr<ID3DBlob> vertexBlob;
    common::ComPtr<ID3DBlob> pixelBlob;
    common::ComPtr<ID3DBlob> errorBlob;
    HRESULT result = ::D3DCompile(
        kVertexShader, std::strlen(kVertexShader), "background.vs", nullptr, nullptr,
        "main", "vs_5_0", 0, 0, vertexBlob.GetAddressOf(), errorBlob.GetAddressOf());
    if (FAILED(result)) {
        const std::string message = errorBlob
                                        ? std::string(
                                              static_cast<const char*>(errorBlob->GetBufferPointer()),
                                              errorBlob->GetBufferSize())
                                        : std::string("unknown shader error");
        return common::Result<void>::failure("background VS compile failed: " + message);
    }
    result = ::D3DCompile(
        kPixelShader, std::strlen(kPixelShader), "background.ps", nullptr, nullptr,
        "main", "ps_5_0", 0, 0, pixelBlob.GetAddressOf(), errorBlob.ReleaseAndGetAddressOf());
    if (FAILED(result)) {
        const std::string message = errorBlob
                                        ? std::string(
                                              static_cast<const char*>(errorBlob->GetBufferPointer()),
                                              errorBlob->GetBufferSize())
                                        : std::string("unknown shader error");
        return common::Result<void>::failure("background PS compile failed: " + message);
    }

    result = m_device->CreateVertexShader(
        vertexBlob->GetBufferPointer(), vertexBlob->GetBufferSize(), nullptr,
        m_vertexShader.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = m_device->CreatePixelShader(
            pixelBlob->GetBufferPointer(), pixelBlob->GetBufferSize(), nullptr,
            m_pixelShader.GetAddressOf());
    }
    if (FAILED(result)) {
        return common::Result<void>::failure("background shader creation failed");
    }

    D3D11_BUFFER_DESC bufferDescription{};
    bufferDescription.ByteWidth = 16;
    bufferDescription.Usage = D3D11_USAGE_DYNAMIC;
    bufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bufferDescription.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    result = m_device->CreateBuffer(
        &bufferDescription, nullptr, m_parameters.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<void>::failure("background constant buffer failed");
    }

    D3D11_SAMPLER_DESC samplerDescription{};
    samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.MaxLOD = D3D11_FLOAT32_MAX;
    result = m_device->CreateSamplerState(
        &samplerDescription, m_sampler.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<void>::failure("background sampler failed");
    }

    D3D11_RASTERIZER_DESC rasterizerDescription{};
    rasterizerDescription.FillMode = D3D11_FILL_SOLID;
    rasterizerDescription.CullMode = D3D11_CULL_NONE;
    rasterizerDescription.DepthClipEnable = TRUE;
    result = m_device->CreateRasterizerState(
        &rasterizerDescription, m_rasterizer.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<void>::failure("background rasterizer failed");
    }
    return common::Result<void>{};
}

common::Result<void> BackgroundRenderer::update(
    const std::filesystem::path& imagePath, float blurRadius) {
    if (!m_vertexShader) {
        return common::Result<void>::failure("background renderer not initialized");
    }
    const std::string path = imagePath.empty() ? std::string{} : imagePath.string();
    if (path != m_loadedPath) {
        m_sourceSrv.Reset();
        m_sourceTexture.Reset();
        m_loadedPath = path;
        m_loadedRadius = -1.0f;
        if (!path.empty()) {
            const auto loaded = loadImage(imagePath);
            if (!loaded) {
                spdlog::warn("background image load failed: {}", loaded.error());
                return loaded;
            }
        }
    }
    if (m_sourceSrv == nullptr) {
        m_blurred = false;
        return common::Result<void>{};
    }

    const float radius = std::clamp(blurRadius, 0.0f, 32.0f);
    if (std::abs(radius - m_loadedRadius) < 0.01f) {
        return common::Result<void>{};
    }
    m_loadedRadius = radius;

    if (radius <= 0.01f) {
        m_blurred = false;
        return common::Result<void>{};
    }
    auto targets = ensureTargets(m_width, m_height);
    if (!targets) {
        return targets;
    }

    renderPass(m_sourceSrv.Get(), m_tempRtv.Get(),
               1.0f / static_cast<float>(m_width), 0.0f, radius);
    renderPass(m_tempSrv.Get(), m_outputRtv.Get(),
               0.0f, 1.0f / static_cast<float>(m_height), radius);
    m_blurred = true;
    return common::Result<void>{};
}

common::Result<void> BackgroundRenderer::loadImage(
    const std::filesystem::path& path) {
    auto image = decodeImageFile(path);
    if (!image) {
        return common::Result<void>::failure(image.error());
    }
    m_width = image.value().width;
    m_height = image.value().height;

    D3D11_TEXTURE2D_DESC description{};
    description.Width = static_cast<UINT>(m_width);
    description.Height = static_cast<UINT>(m_height);
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_IMMUTABLE;
    description.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = image.value().bgra.data();
    data.SysMemPitch = static_cast<UINT>(m_width) * 4;
    HRESULT result = m_device->CreateTexture2D(
        &description, &data, m_sourceTexture.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<void>::failure("background texture creation failed");
    }
    result = m_device->CreateShaderResourceView(
        m_sourceTexture.Get(), nullptr, m_sourceSrv.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<void>::failure("background SRV creation failed");
    }
    m_tempTexture.Reset();
    m_tempRtv.Reset();
    m_tempSrv.Reset();
    m_outputTexture.Reset();
    m_outputRtv.Reset();
    m_outputSrv.Reset();
    return common::Result<void>{};
}

common::Result<void> BackgroundRenderer::ensureTargets(int width, int height) {
    if (m_tempTexture && m_width == width && m_height == height) {
        return common::Result<void>{};
    }

    auto createTarget = [&](common::ComPtr<ID3D11Texture2D>& texture,
                            common::ComPtr<ID3D11RenderTargetView>& rtv,
                            common::ComPtr<ID3D11ShaderResourceView>& srv)
        -> common::Result<void> {
        D3D11_TEXTURE2D_DESC description{};
        description.Width = static_cast<UINT>(width);
        description.Height = static_cast<UINT>(height);
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        HRESULT result = m_device->CreateTexture2D(
            &description, nullptr, texture.GetAddressOf());
        if (FAILED(result)) {
            return common::Result<void>::failure("background blur texture failed");
        }
        result = m_device->CreateRenderTargetView(texture.Get(), nullptr, rtv.GetAddressOf());
        if (FAILED(result)) {
            return common::Result<void>::failure("background blur RTV failed");
        }
        result = m_device->CreateShaderResourceView(texture.Get(), nullptr, srv.GetAddressOf());
        if (FAILED(result)) {
            return common::Result<void>::failure("background blur SRV failed");
        }
        return common::Result<void>{};
    };

    auto result = createTarget(m_tempTexture, m_tempRtv, m_tempSrv);
    if (!result) {
        return result;
    }
    return createTarget(m_outputTexture, m_outputRtv, m_outputSrv);
}

void BackgroundRenderer::renderPass(
    ID3D11ShaderResourceView* source, ID3D11RenderTargetView* target,
    float texelX, float texelY, float radius) {
    struct Parameters {
        float texelX;
        float texelY;
        float radius;
        float padding;
    } parameters{texelX, texelY, radius, 0.0f};

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(m_context->Map(m_parameters.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0,
                                 &mapped))) {
        std::memcpy(mapped.pData, &parameters, sizeof(parameters));
        m_context->Unmap(m_parameters.Get(), 0);
    }

    ID3D11RenderTargetView* renderTargets[] = {target};
    m_context->OMSetRenderTargets(1, renderTargets, nullptr);
    D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(m_width),
                            static_cast<float>(m_height), 0.0f, 1.0f};
    m_context->RSSetViewports(1, &viewport);
    m_context->IASetInputLayout(nullptr);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->RSSetState(m_rasterizer.Get());
    m_context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
    m_context->PSSetShader(m_pixelShader.Get(), nullptr, 0);
    ID3D11Buffer* buffers[] = {m_parameters.Get()};
    m_context->PSSetConstantBuffers(0, 1, buffers);
    m_context->PSSetShaderResources(0, 1, &source);
    ID3D11SamplerState* samplers[] = {m_sampler.Get()};
    m_context->PSSetSamplers(0, 1, samplers);
    m_context->Draw(3, 0);
    m_context->OMSetRenderTargets(0, nullptr, nullptr);
}

ImTextureID BackgroundRenderer::textureId() const noexcept {
    if (m_blurred) {
        return reinterpret_cast<ImTextureID>(m_outputSrv.Get());
    }
    return reinterpret_cast<ImTextureID>(m_sourceSrv.Get());
}

}  // namespace ra::client
