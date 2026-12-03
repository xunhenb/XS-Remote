#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "ra/common/Result.h"

namespace ra::common {

inline constexpr std::size_t kMediaEnvelopeSize = 5;
inline constexpr std::size_t kVideoHeaderSize = 24;
inline constexpr std::size_t kMaxDatagramBytes = 1200;
inline constexpr std::size_t kMaxVideoPayloadBytes =
    kMaxDatagramBytes - kMediaEnvelopeSize - kVideoHeaderSize;

// 单帧数据分片上限。留出 4 字节长度 + 冗余包空间，保证 FEC 包也不超过 MTU。
inline constexpr std::size_t kMaxVideoChunkBytes = 1100;
inline constexpr std::size_t kFecHeaderBytes = 4;
inline constexpr std::uint16_t kVideoMagic = 0x5241;  // "RA"
inline constexpr std::uint8_t kVideoVersion = 1;

enum class MediaPacketKind : std::uint8_t {
    Video = 1,
    Kcp = 2,
    Nack = 3,
    Probe = 4,
    ProbeAck = 5,
    Control = 6,
};

struct MediaEnvelope {
    std::uint32_t token = 0;
    MediaPacketKind kind = MediaPacketKind::Video;
};

struct VideoHeader {
    std::uint8_t flags = 0;
    std::uint32_t frameId = 0;
    std::uint16_t packetIndex = 0;
    std::uint16_t packetCount = 0;
    std::uint8_t quality = 0;
    std::uint8_t reserved[3] = {0, 0, 0};  // FEC 包用 reserved[0] 存冗余包数
    std::uint64_t sendTimestampUs = 0;
};

inline constexpr std::uint8_t kVideoFlagKeyFrame = 0x01;
inline constexpr std::uint8_t kVideoFlagFec = 0x02;
inline constexpr std::uint8_t kVideoFlagControl = 0x04;
inline constexpr std::uint8_t kVideoFlagRetransmit = 0x08;
inline constexpr std::uint8_t kVideoFlagLastFragment = 0x10;

[[nodiscard]] std::array<std::uint8_t, kMediaEnvelopeSize> encodeMediaEnvelope(
    std::uint32_t token, MediaPacketKind kind);
[[nodiscard]] Result<MediaEnvelope> decodeMediaEnvelope(
    std::span<const std::uint8_t> bytes);

[[nodiscard]] std::array<std::uint8_t, kVideoHeaderSize> encodeVideoHeader(
    const VideoHeader& header);
[[nodiscard]] Result<VideoHeader> decodeVideoHeader(
    std::span<const std::uint8_t> bytes);

// 文件通道：4B magic + 1B cmd + 8B offset + 4B len = 17B
inline constexpr std::uint32_t kFileMagic = 0x52414631;  // "RAF1"
inline constexpr std::size_t kFileHeaderSize = 17;

enum class FileCommand : std::uint8_t {
    Hello = 1,
    Meta = 2,
    Data = 3,
    Ack = 4,
    Finish = 5,
    Cancel = 6,
};

struct FileFrameHeader {
    FileCommand command = FileCommand::Hello;
    std::uint64_t offset = 0;
    std::uint32_t payloadLength = 0;
};

[[nodiscard]] std::array<std::uint8_t, kFileHeaderSize> encodeFileHeader(
    const FileFrameHeader& header);
[[nodiscard]] Result<FileFrameHeader> decodeFileHeader(
    std::span<const std::uint8_t> bytes);

}  // namespace ra::common
