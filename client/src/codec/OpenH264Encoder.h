#pragma once

#include <memory>
#include <string>

#include "codec/IVideoEncoder.h"

namespace ra::client {

// Cisco OpenH264 软件编码器（静态链接）。Win7 上没有 MF H.264 编码器时用它兜底。
class OpenH264Encoder final : public IVideoEncoder {
public:
    OpenH264Encoder();
    ~OpenH264Encoder() override;

    OpenH264Encoder(const OpenH264Encoder&) = delete;
    OpenH264Encoder& operator=(const OpenH264Encoder&) = delete;

    [[nodiscard]] static bool available();

    [[nodiscard]] common::Result<void> configure(
        int width, int height, int fps, int bitrateKbps) override;
    [[nodiscard]] common::Result<EncodedVideoFrame> encode(
        const std::uint8_t* bgra, int width, int height, int stride,
        bool forceKeyframe) override;
    void setBitrate(int bitrateKbps) override;
    [[nodiscard]] std::string name() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace ra::client
