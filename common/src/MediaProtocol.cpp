#include "ra/common/MediaProtocol.h"

#include <algorithm>

#include <spdlog/fmt/fmt.h>

namespace ra::common {
namespace {

void writeU16(std::uint8_t* output, std::uint16_t value) noexcept {
    output[0] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    output[1] = static_cast<std::uint8_t>(value & 0xFF);
}

void writeU32(std::uint8_t* output, std::uint32_t value) noexcept {
    output[0] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
    output[1] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
    output[2] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    output[3] = static_cast<std::uint8_t>(value & 0xFF);
}

void writeU64(std::uint8_t* output, std::uint64_t value) noexcept {
    for (int index = 7; index >= 0; --index) {
        output[7 - index] = static_cast<std::uint8_t>((value >> (index * 8)) & 0xFF);
    }
}

std::uint16_t readU16(const std::uint8_t* input) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(input[0]) << 8) | input[1]);
}

std::uint32_t readU32(const std::uint8_t* input) noexcept {
    return (static_cast<std::uint32_t>(input[0]) << 24) |
           (static_cast<std::uint32_t>(input[1]) << 16) |
           (static_cast<std::uint32_t>(input[2]) << 8) |
           input[3];
}

std::uint64_t readU64(const std::uint8_t* input) noexcept {
    std::uint64_t value = 0;
    for (int index = 0; index < 8; ++index) {
        value = (value << 8) | input[index];
    }
    return value;
}

}  // namespace

std::array<std::uint8_t, kMediaEnvelopeSize> encodeMediaEnvelope(
    std::uint32_t token, MediaPacketKind kind) {
    std::array<std::uint8_t, kMediaEnvelopeSize> bytes{};
    writeU32(bytes.data(), token);
    bytes[4] = static_cast<std::uint8_t>(kind);
    return bytes;
}

Result<MediaEnvelope> decodeMediaEnvelope(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < kMediaEnvelopeSize) {
        return Result<MediaEnvelope>::failure("media envelope truncated");
    }
    return MediaEnvelope{readU32(bytes.data()),
                         static_cast<MediaPacketKind>(bytes[4])};
}

std::array<std::uint8_t, kVideoHeaderSize> encodeVideoHeader(
    const VideoHeader& header) {
    std::array<std::uint8_t, kVideoHeaderSize> bytes{};
    writeU16(bytes.data(), kVideoMagic);
    bytes[2] = kVideoVersion;
    bytes[3] = header.flags;
    writeU32(bytes.data() + 4, header.frameId);
    writeU16(bytes.data() + 8, header.packetIndex);
    writeU16(bytes.data() + 10, header.packetCount);
    bytes[12] = header.quality;
    bytes[13] = header.reserved[0];
    bytes[14] = header.reserved[1];
    bytes[15] = header.reserved[2];
    writeU64(bytes.data() + 16, header.sendTimestampUs);
    return bytes;
}

Result<VideoHeader> decodeVideoHeader(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < kVideoHeaderSize) {
        return Result<VideoHeader>::failure("video header truncated");
    }
    if (readU16(bytes.data()) != kVideoMagic) {
        return Result<VideoHeader>::failure("invalid video magic");
    }
    if (bytes[2] != kVideoVersion) {
        return Result<VideoHeader>::failure(
            fmt::format("unsupported video version {}", bytes[2]));
    }
    VideoHeader header;
    header.flags = bytes[3];
    header.frameId = readU32(bytes.data() + 4);
    header.packetIndex = readU16(bytes.data() + 8);
    header.packetCount = readU16(bytes.data() + 10);
    header.quality = bytes[12];
    header.reserved[0] = bytes[13];
    header.reserved[1] = bytes[14];
    header.reserved[2] = bytes[15];
    header.sendTimestampUs = readU64(bytes.data() + 16);
    if (header.packetCount == 0 || header.packetIndex >= header.packetCount) {
        return Result<VideoHeader>::failure("invalid video packet index/count");
    }
    return header;
}

std::array<std::uint8_t, kFileHeaderSize> encodeFileHeader(
    const FileFrameHeader& header) {
    std::array<std::uint8_t, kFileHeaderSize> bytes{};
    writeU32(bytes.data(), kFileMagic);
    bytes[4] = static_cast<std::uint8_t>(header.command);
    writeU64(bytes.data() + 5, header.offset);
    writeU32(bytes.data() + 13, header.payloadLength);
    return bytes;
}

Result<FileFrameHeader> decodeFileHeader(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < kFileHeaderSize) {
        return Result<FileFrameHeader>::failure("file header truncated");
    }
    if (readU32(bytes.data()) != kFileMagic) {
        return Result<FileFrameHeader>::failure("invalid file magic");
    }
    FileFrameHeader header;
    header.command = static_cast<FileCommand>(bytes[4]);
    header.offset = readU64(bytes.data() + 5);
    header.payloadLength = readU32(bytes.data() + 13);
    if (header.payloadLength > 4u * 1024u * 1024u) {
        return Result<FileFrameHeader>::failure("file payload too large");
    }
    return header;
}

}  // namespace ra::common
