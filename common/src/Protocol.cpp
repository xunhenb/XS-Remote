#include "ra/common/Protocol.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include <spdlog/fmt/fmt.h>

namespace ra::common {
namespace {

void writeU16(std::byte* output, std::uint16_t value) noexcept {
    output[0] = static_cast<std::byte>((value >> 8) & 0xFFu);
    output[1] = static_cast<std::byte>(value & 0xFFu);
}

void writeU32(std::byte* output, std::uint32_t value) noexcept {
    output[0] = static_cast<std::byte>((value >> 24) & 0xFFu);
    output[1] = static_cast<std::byte>((value >> 16) & 0xFFu);
    output[2] = static_cast<std::byte>((value >> 8) & 0xFFu);
    output[3] = static_cast<std::byte>(value & 0xFFu);
}

std::uint16_t readU16(const std::byte* input) noexcept {
    return static_cast<std::uint16_t>(
        (std::to_integer<std::uint16_t>(input[0]) << 8) |
        std::to_integer<std::uint16_t>(input[1]));
}

std::uint32_t readU32(const std::byte* input) noexcept {
    return (std::to_integer<std::uint32_t>(input[0]) << 24) |
           (std::to_integer<std::uint32_t>(input[1]) << 16) |
           (std::to_integer<std::uint32_t>(input[2]) << 8) |
           std::to_integer<std::uint32_t>(input[3]);
}

}  // namespace

std::array<std::byte, kSignalHeaderSize> encodeSignalHeader(
    SignalType type, std::uint32_t payloadLength) {
    std::array<std::byte, kSignalHeaderSize> bytes{};
    writeU32(bytes.data(), kSignalMagic);
    writeU16(bytes.data() + 4, static_cast<std::uint16_t>(type));
    writeU32(bytes.data() + 6, payloadLength);
    return bytes;
}

Result<SignalHeader> decodeSignalHeader(
    std::span<const std::byte, kSignalHeaderSize> bytes) {
    const std::uint32_t magic = readU32(bytes.data());
    if (magic != kSignalMagic) {
        return Result<SignalHeader>::failure(fmt::format(
            "invalid signal magic: 0x{:08X}", magic));
    }

    const std::uint32_t payloadLength = readU32(bytes.data() + 6);
    if (payloadLength > kMaxSignalPayloadBytes) {
        return Result<SignalHeader>::failure(fmt::format(
            "signal payload too large: {} bytes (max {})",
            payloadLength, kMaxSignalPayloadBytes));
    }

    return SignalHeader{
        static_cast<SignalType>(readU16(bytes.data() + 4)),
        payloadLength,
    };
}

std::vector<std::byte> encodeSignalFrame(SignalType type, std::string_view payload) {
    if (payload.size() > kMaxSignalPayloadBytes) {
        return {};
    }

    const auto header =
        encodeSignalHeader(type, static_cast<std::uint32_t>(payload.size()));
    std::vector<std::byte> frame;
    frame.reserve(header.size() + payload.size());
    frame.insert(frame.end(), header.begin(), header.end());

    if (!payload.empty()) {
        const auto* payloadBytes = reinterpret_cast<const std::byte*>(payload.data());
        frame.insert(frame.end(), payloadBytes, payloadBytes + payload.size());
    }
    return frame;
}

std::string_view signalTypeName(SignalType type) noexcept {
    switch (type) {
        case SignalType::Hello: return "Hello";
        case SignalType::Register: return "Register";
        case SignalType::RegisterResp: return "RegisterResp";
        case SignalType::Login: return "Login";
        case SignalType::LoginResp: return "LoginResp";
        case SignalType::Heartbeat: return "Heartbeat";
        case SignalType::HeartbeatResp: return "HeartbeatResp";
        case SignalType::DeviceList: return "DeviceList";
        case SignalType::DeviceUpdate: return "DeviceUpdate";
        case SignalType::ConnectReq: return "ConnectReq";
        case SignalType::ConnectResp: return "ConnectResp";
        case SignalType::IceCandidate: return "IceCandidate";
        case SignalType::RelayAssign: return "RelayAssign";
        case SignalType::Disconnect: return "Disconnect";
        case SignalType::AccountUpdate: return "AccountUpdate";
        case SignalType::Error: return "Error";
        case SignalType::Ping: return "Ping";
        case SignalType::Pong: return "Pong";
        case SignalType::Control: return "Control";
    }
    return "Unknown";
}

}  // namespace ra::common
