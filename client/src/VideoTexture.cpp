#include "VideoTexture.h"

#include <algorithm>
#include <cstring>

namespace ra::client {

bool VideoTexture::update(
    ID3D11Device* device, ID3D11DeviceContext* context,
    const DecodedImage& image) {
    if (device == nullptr || context == nullptr || image.width <= 0 ||
        image.height <= 0 ||
        image.bgra.size() < static_cast<std::size_t>(image.width) * image.height * 4) {
        return false;
    }

    if (!m_texture || m_width != image.width || m_height != image.height) {
        reset();
        D3D11_TEXTURE2D_DESC description{};
        description.Width = static_cast<UINT>(image.width);
        description.Height = static_cast<UINT>(image.height);
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DYNAMIC;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateTexture2D(
                &description, nullptr, m_texture.GetAddressOf()))) {
            return false;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC viewDescription{};
        viewDescription.Format = description.Format;
        viewDescription.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        viewDescription.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(
                m_texture.Get(), &viewDescription, m_srv.GetAddressOf()))) {
            reset();
            return false;
        }
        m_width = image.width;
        m_height = image.height;
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(m_texture.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0,
                            &mapped))) {
        return false;
    }
    auto* destination = static_cast<std::uint8_t*>(mapped.pData);
    for (int row = 0; row < image.height; ++row) {
        std::memcpy(
            destination + static_cast<std::size_t>(row) * mapped.RowPitch,
            image.bgra.data() + static_cast<std::size_t>(row) * image.width * 4,
            static_cast<std::size_t>(image.width) * 4);
    }
    context->Unmap(m_texture.Get(), 0);
    return true;
}

void VideoTexture::reset() {
    m_srv.Reset();
    m_texture.Reset();
    m_width = 0;
    m_height = 0;
}

}  // namespace ra::client
