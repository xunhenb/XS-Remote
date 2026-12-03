#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "codec/IVideoEncoder.h"
#include "codec/JpegCodec.h"
#include "ra/common/Result.h"

namespace ra::client {

// Media Foundation 硬件 H.264 编码器。优先枚举 MFT_CATEGORY_VIDEO_ENCODER
// 的硬件实现（NVENC / QSV / AMF），失败时退回系统软件编码器。
// 只在采集线程使用，内部状态不跨线程。
class H264Encoder final : public IVideoEncoder {
public:
    H264Encoder();
    ~H264Encoder() override;

    H264Encoder(const H264Encoder&) = delete;
    H264Encoder& operator=(const H264Encoder&) = delete;

    [[nodiscard]] common::Result<void> configure(
        int width, int height, int fps, int bitrateKbps) override;

    // bytes 为空表示编码器本次没有输出（内部有一帧流水线延迟）。
    [[nodiscard]] common::Result<EncodedVideoFrame> encode(
        const std::uint8_t* bgra, int width, int height, int stride,
        bool forceKeyframe) override;

    void setBitrate(int bitrateKbps) override;
    [[nodiscard]] std::string name() const override;
    [[nodiscard]] static bool isAvailable();
    [[nodiscard]] bool hardware() const noexcept;

private:
    [[nodiscard]] common::Result<void> rebuild(int width, int height, int fps,
                                               int bitrateKbps);

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// Media Foundation H.264 解码器（软件 MFT，输出 NV12 后在 CPU 转 BGRA）。
// 只在接收线程使用。
class H264Decoder {
public:
    H264Decoder();
    ~H264Decoder();

    H264Decoder(const H264Decoder&) = delete;
    H264Decoder& operator=(const H264Decoder&) = delete;

    // produced=false 表示这一帧还没解出图像（解码器有一帧延迟）。
    [[nodiscard]] common::Result<DecodedImage> decode(
        const std::uint8_t* data, std::size_t size, bool& produced);

    [[nodiscard]] std::string name() const;

private:
    [[nodiscard]] common::Result<void> rebuild(int width, int height, int fps,
                                               int bitrateKbps);

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace ra::client
