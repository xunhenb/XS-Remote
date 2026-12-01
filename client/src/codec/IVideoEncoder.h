#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ra/common/Result.h"

namespace ra::client {

// 视频编码器抽象。v1 使用 JPEG；后续 H.264 硬编只需实现该接口。
class IVideoEncoder {
public:
    virtual ~IVideoEncoder() = default;

    [[nodiscard]] virtual common::Result<std::vector<std::uint8_t>> encode(
        const std::uint8_t* bgra, int width, int height, int stride,
        int quality) = 0;

    [[nodiscard]] virtual std::string name() const = 0;
};

}  // namespace ra::client
