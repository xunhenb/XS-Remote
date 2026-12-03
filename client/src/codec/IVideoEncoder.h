#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ra/common/Result.h"

namespace ra::client {

// 一个编码后的访问单元（H.264 Annex-B），带关键帧标记。
struct EncodedVideoFrame {
    std::vector<std::uint8_t> bytes;
    bool keyframe = false;
};

// 视频编码器抽象。v1 用 Media Foundation 硬件 H.264；
// 老的 WIC-JPEG 实现已从链路里移除。
class IVideoEncoder {
public:
    virtual ~IVideoEncoder() = default;

    [[nodiscard]] virtual common::Result<void> configure(
        int width, int height, int fps, int bitrateKbps) = 0;

    [[nodiscard]] virtual common::Result<EncodedVideoFrame> encode(
        const std::uint8_t* bgra, int width, int height, int stride,
        bool forceKeyframe) = 0;

    virtual void setBitrate(int bitrateKbps) = 0;

    [[nodiscard]] virtual std::string name() const = 0;
};

}  // namespace ra::client
