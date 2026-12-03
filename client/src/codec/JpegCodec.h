#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

#include "ra/common/Result.h"

namespace ra::client {

// 解码后的 BGRA 图像（视频帧或背景图共用）。
struct DecodedImage {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> bgra;
};

// 用 WIC 读取 PNG/JPG 等静态图片，供背景图使用。
// 视频链路已改为 H.264，不再走 WIC-JPEG 逐帧编码。
[[nodiscard]] common::Result<DecodedImage> decodeImageFile(
    const std::filesystem::path& path);

}  // namespace ra::client
