#include "codec/VideoEncoderFactory.h"

#include "codec/H264Codec.h"
#include "codec/OpenH264Encoder.h"

#include <Windows.h>

namespace ra::client {

std::unique_ptr<IVideoEncoder> createVideoEncoder() {
    char forceOpenH264[8]{};
    const bool preferOpenH264 =
        ::GetEnvironmentVariableA("RA_FORCE_OPENH264", forceOpenH264,
                                  sizeof(forceOpenH264)) > 0;
    if (preferOpenH264 && OpenH264Encoder::available()) {
        return std::make_unique<OpenH264Encoder>();
    }
    if (H264Encoder::isAvailable()) {
        return std::make_unique<H264Encoder>();
    }
    if (OpenH264Encoder::available()) {
        return std::make_unique<OpenH264Encoder>();
    }
    return nullptr;
}

}  // namespace ra::client
