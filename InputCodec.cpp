#include "input/InputCodec.h"

namespace ra::client {

std::vector<std::uint8_t> encodeInputEvent(const InputEvent& event) {
    std::vector<std::uint8_t> bytes(16);
    bytes[0] = static_cast<std::uint8_t>(event.type);
    bytes[1] = event.flags;
    bytes[2] = static_cast<std::uint8_t>((event.monitor >> 8) & 0xFF);
    bytes[3] = static_cast<std::uint8_t>(event.monitor & 0xFF);
    for (int index = 0; index < 4; ++index) {
        bytes[4 + index] = static_cast<std::uint8_t>((event.x >> (24 - index * 8)) & 0xFF);
        bytes[8 + index] = static_cast<std::uint8_t>((event.y >> (24 - index * 8)) & 0xFF);
        bytes[12 + index] =
            static_cast<std::uint8_t>((event.data >> (24 - index * 8)) & 0xFF);
    }
    return bytes;
}

bool decodeInputEvent(std::span<const std::uint8_t> bytes, InputEvent& event) {
    if (bytes.size() < 16) {
        return false;
    }
    event.type = static_cast<InputEventType>(bytes[0]);
    event.flags = bytes[1];
    event.monitor = static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(bytes[2]) << 8) | bytes[3]);
    const auto read32 = [&bytes](int offset) {
        return (static_cast<std::int32_t>(bytes[offset]) << 24) |
               (static_cast<std::int32_t>(bytes[offset + 1]) << 16) |
               (static_cast<std::int32_t>(bytes[offset + 2]) << 8) |
               static_cast<std::int32_t>(bytes[offset + 3]);
    };
    event.x = read32(4);
    event.y = read32(8);
    event.data = read32(12);
    return true;
}

}  // namespace ra::client
