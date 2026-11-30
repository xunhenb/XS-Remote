#pragma once

#include <cstdint>

#include <Windows.h>
#include <d3d11.h>
#include <imgui.h>

#include "codec/JpegCodec.h"
#include "ra/common/ComPtr.h"

namespace ra::client {

class VideoTexture {
public:
    VideoTexture() = default;
    ~VideoTexture() = default;

    VideoTexture(const VideoTexture&) = delete;
    VideoTexture& operator=(const VideoTexture&) = delete;

    [[nodiscard]] bool update(
        ID3D11Device* device, ID3D11DeviceContext* context,
        const DecodedImage& image);
    void reset();

    [[nodiscard]] ImTextureID textureId() const noexcept {
        return reinterpret_cast<ImTextureID>(m_srv.Get());
    }
    [[nodiscard]] int width() const noexcept { return m_width; }
    [[nodiscard]] int height() const noexcept { return m_height; }
    [[nodiscard]] bool valid() const noexcept { return m_srv != nullptr; }

private:
    common::ComPtr<ID3D11Texture2D> m_texture;
    common::ComPtr<ID3D11ShaderResourceView> m_srv;
    int m_width = 0;
    int m_height = 0;
};

}  // namespace ra::client
