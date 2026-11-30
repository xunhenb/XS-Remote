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

inline constexpr std::size_t kSha256Bytes = 32;
inline constexpr std::size_t kSaltBytes = 16;
inline constexpr std::uint32_t kPasswordIterations = 120000;

using Sha256Digest = std::array<std::uint8_t, kSha256Bytes>;
using Salt = std::array<std::uint8_t, kSaltBytes>;

// Windows CNG（BCrypt）实现。工程仍保留 OpenSSL/vcpkg 依赖，后续可在
// Crypto 层替换为 OpenSSL 后端而不影响调用方。
[[nodiscard]] Result<Sha256Digest> sha256(std::span<const std::uint8_t> data);
[[nodiscard]] Result<std::vector<std::uint8_t>> pbkdf2Sha256(
    std::string_view password, std::span<const std::uint8_t> salt,
    std::uint32_t iterations, std::size_t outputBytes = kSha256Bytes);
[[nodiscard]] Result<Salt> randomSalt();
[[nodiscard]] Result<std::vector<std::uint8_t>> randomBytes(std::size_t count);
[[nodiscard]] std::string randomUuid();
[[nodiscard]] bool constantTimeEquals(
    std::span<const std::uint8_t> left, std::span<const std::uint8_t> right) noexcept;

[[nodiscard]] std::string hexEncode(std::span<const std::uint8_t> bytes);
[[nodiscard]] Result<std::vector<std::uint8_t>> hexDecode(std::string_view text);

[[nodiscard]] std::string base64Encode(std::span<const std::uint8_t> bytes);
[[nodiscard]] Result<std::vector<std::uint8_t>> base64Decode(std::string_view text);

// 密码学登录材料：服务端只看到 SHA-256 派生值，不接触用户明文密码。
[[nodiscard]] std::string deriveClientAuthHash(
    std::string_view username, std::string_view password);

// DPAPI：仅当前 Windows 用户可解密。
[[nodiscard]] Result<std::string> dpapiProtect(std::string_view plaintext);
[[nodiscard]] Result<std::string> dpapiUnprotect(std::string_view ciphertext);

}  // namespace ra::common
