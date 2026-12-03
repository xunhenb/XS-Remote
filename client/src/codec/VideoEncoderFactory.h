#pragma once

#include <memory>

#include "codec/IVideoEncoder.h"

namespace ra::client {

// 优先 MF 硬件/软件 H.264；Win7 上没有 MF 编码器时退回 OpenH264。
[[nodiscard]] std::unique_ptr<IVideoEncoder> createVideoEncoder();

}  // namespace ra::client
