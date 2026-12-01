#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

#include <wincodec.h>

#include "codec/IVideoEncoder.h"
#include "ra/common/ComPtr.h"

namespace ra::client {

struct DecodedImage {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> bgra;
};

// 本地验证使用 Windows WIC 的 JPEG 编解码。工程同时保留 vcpkg
// libjpeg-turbo 依赖，后续可替换为 libjpeg-turbo 的 TurboJPEG 实现。
class WicJpegEncoder final : public IVideoEncoder {
public:
    WicJpegEncoder();
    ~WicJpegEncoder() override;

    [[nodiscard]] common::Result<std::vector<std::uint8_t>> encode(
        const std::uint8_t* bgra, int width, int height, int stride,
        int quality) override;
    [[nodiscard]] std::string name() const override { return "WIC-JPEG"; }

private:
    [[nodiscard]] common::Result<void> ensureFactory();

    common::ComPtr<IWICImagingFactory> m_factory;
    bool m_comInitialized = false;
};

[[nodiscard]] common::Result<DecodedImage> decodeImageFile(
    const std::filesystem::path& path);

class WicJpegDecoder {
public:
    WicJpegDecoder();
    ~WicJpegDecoder();

    [[nodiscard]] common::Result<DecodedImage> decode(
        const std::uint8_t* jpeg, std::size_t size);

private:
    [[nodiscard]] common::Result<void> ensureFactory();

    common::ComPtr<IWICImagingFactory> m_factory;
    bool m_comInitialized = false;
};

}  // namespace ra::client
