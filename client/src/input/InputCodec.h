#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace ra::client {

enum class InputEventType : std::uint8_t {
    MouseMove = 1,
    MouseButton = 2,
    MouseWheel = 3,
    Key = 4,
    MonitorSelect = 5,
    VideoConfig = 6,
    ReceiverReport = 7,
};

struct InputEvent {
    InputEventType type = InputEventType::MouseMove;
    std::uint8_t flags = 0;
    std::uint16_t monitor = 0;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t data = 0;
};

inline constexpr std::uint8_t kMouseButtonLeft = 1;
inline constexpr std::uint8_t kMouseButtonRight = 2;
inline constexpr std::uint8_t kMouseButtonMiddle = 4;

[[nodiscard]] std::vector<std::uint8_t> encodeInputEvent(const InputEvent& event);
[[nodiscard]] bool decodeInputEvent(
    std::span<const std::uint8_t> bytes, InputEvent& event);

}  // namespace ra::client
