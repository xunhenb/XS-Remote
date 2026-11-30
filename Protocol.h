#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ra/common/Result.h"

namespace ra::common {

// 信令通道（TCP）定长头：
// [4B magic "RAS1"][2B type][4B payload length]，网络字节序（大端）。
inline constexpr std::uint32_t kSignalMagic = 0x52415331u;  // 'R' 'A' 'S' '1'
inline constexpr std::size_t kSignalHeaderSize = 10;
inline constexpr std::uint32_t kMaxSignalPayloadBytes = 1024u * 1024u;
inline constexpr std::uint32_t kProtocolVersion = 1;

enum class SignalType : std::uint16_t {
    Hello = 1,
    Register = 2,
    RegisterResp = 3,
    Login = 4,
    LoginResp = 5,
    Heartbeat = 6,
    HeartbeatResp = 7,
    DeviceList = 8,
    DeviceUpdate = 9,
    ConnectReq = 10,
    ConnectResp = 11,
    IceCandidate = 12,
    RelayAssign = 13,
    Disconnect = 14,
    AccountUpdate = 15,
    Error = 16,
    Ping = 17,
    Pong = 18,
    Control = 19,
};

struct SignalHeader {
    SignalType type = SignalType::Error;
    std::uint32_t payloadLength = 0;
};

struct SignalFrame {
    SignalType type = SignalType::Error;
    std::string payload;
};

[[nodiscard]] std::array<std::byte, kSignalHeaderSize> encodeSignalHeader(
    SignalType type, std::uint32_t payloadLength);

[[nodiscard]] Result<SignalHeader> decodeSignalHeader(
    std::span<const std::byte, kSignalHeaderSize> bytes);

// 编码完整帧。payload 超过 kMaxSignalPayloadBytes 时返回空 vector。
[[nodiscard]] std::vector<std::byte> encodeSignalFrame(
    SignalType type, std::string_view payload);

[[nodiscard]] std::string_view signalTypeName(SignalType type) noexcept;

}  // namespace ra::common
