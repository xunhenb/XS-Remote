#include "ra/common/Crypto.h"

#include <algorithm>
#include <cstring>
#include <limits>

#include <Windows.h>
#include <bcrypt.h>
#include <dpapi.h>
#include <spdlog/fmt/fmt.h>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")

namespace ra::common {
namespace {

bool ntSuccess(NTSTATUS status) noexcept {
    return status >= 0;
}

Result<std::vector<std::uint8_t>> derivePbkdf2(
    std::string_view password, std::span<const std::uint8_t> salt,
    std::uint32_t iterations, std::size_t outputBytes) {
    if (salt.empty() || iterations == 0 || outputBytes == 0) {
        return Result<std::vector<std::uint8_t>>::failure("invalid PBKDF2 parameters");
    }

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    NTSTATUS status = ::BCryptOpenAlgorithmProvider(
        &algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (!ntSuccess(status)) {
        return Result<std::vector<std::uint8_t>>::failure(
            fmt::format("BCryptOpenAlgorithmProvider failed: 0x{:08X}",
                        static_cast<std::uint32_t>(status)));
    }

    std::vector<std::uint8_t> output(outputBytes);
    status = ::BCryptDeriveKeyPBKDF2(
        algorithm,
        reinterpret_cast<PUCHAR>(const_cast<char*>(password.data())),
        static_cast<ULONG>(password.size()),
        reinterpret_cast<PUCHAR>(const_cast<std::uint8_t*>(salt.data())),
        static_cast<ULONG>(salt.size()), iterations, output.data(),
        static_cast<ULONG>(output.size()), 0);
    ::BCryptCloseAlgorithmProvider(algorithm, 0);

    if (!ntSuccess(status)) {
        return Result<std::vector<std::uint8_t>>::failure(
            fmt::format("BCryptDeriveKeyPBKDF2 failed: 0x{:08X}",
                        static_cast<std::uint32_t>(status)));
    }
    return output;
}

}  // namespace

Result<Sha256Digest> sha256(std::span<const std::uint8_t> data) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    NTSTATUS status = ::BCryptOpenAlgorithmProvider(
        &algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (!ntSuccess(status)) {
        return Result<Sha256Digest>::failure(
            fmt::format("BCryptOpenAlgorithmProvider(SHA256) failed: 0x{:08X}",
                        static_cast<std::uint32_t>(status)));
    }

    BCRYPT_HASH_HANDLE hash = nullptr;
    status = ::BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
    if (ntSuccess(status)) {
        status = ::BCryptHashData(
            hash, const_cast<PUCHAR>(data.data()), static_cast<ULONG>(data.size()), 0);
    }

    Sha256Digest digest{};
    if (ntSuccess(status)) {
        status = ::BCryptFinishHash(hash, digest.data(),
                                    static_cast<ULONG>(digest.size()), 0);
    }

    if (hash != nullptr) {
        ::BCryptDestroyHash(hash);
    }
    ::BCryptCloseAlgorithmProvider(algorithm, 0);

    if (!ntSuccess(status)) {
        return Result<Sha256Digest>::failure(
            fmt::format("SHA256 failed: 0x{:08X}", static_cast<std::uint32_t>(status)));
    }
    return digest;
}

Result<std::vector<std::uint8_t>> pbkdf2Sha256(
    std::string_view password, std::span<const std::uint8_t> salt,
    std::uint32_t iterations, std::size_t outputBytes) {
    return derivePbkdf2(password, salt, iterations, outputBytes);
}

Result<Salt> randomSalt() {
    Salt salt{};
    const NTSTATUS status = ::BCryptGenRandom(
        nullptr, salt.data(), static_cast<ULONG>(salt.size()),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (!ntSuccess(status)) {
        return Result<Salt>::failure(fmt::format(
            "BCryptGenRandom failed: 0x{:08X}", static_cast<std::uint32_t>(status)));
    }
    return salt;
}

Result<std::vector<std::uint8_t>> randomBytes(std::size_t count) {
    if (count == 0 || count > static_cast<std::size_t>(std::numeric_limits<ULONG>::max())) {
        return Result<std::vector<std::uint8_t>>::failure("invalid random byte count");
    }
    std::vector<std::uint8_t> bytes(count);
    const NTSTATUS status = ::BCryptGenRandom(
        nullptr, bytes.data(), static_cast<ULONG>(bytes.size()),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (!ntSuccess(status)) {
        return Result<std::vector<std::uint8_t>>::failure(fmt::format(
            "BCryptGenRandom failed: 0x{:08X}", static_cast<std::uint32_t>(status)));
    }
    return bytes;
}

std::string randomUuid() {
    auto random = randomBytes(16);
    if (!random) {
        return {};
    }
    auto bytes = random.value();
    bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0F) | 0x40);
    bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3F) | 0x80);

    const auto byteAt = [&bytes](std::size_t index) {
        return static_cast<unsigned>(bytes[index]);
    };
    return fmt::format(
        "{:02x}{:02x}{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}-"
        "{:02x}{:02x}{:02x}{:02x}{:02x}{:02x}",
        byteAt(0), byteAt(1), byteAt(2), byteAt(3), byteAt(4), byteAt(5),
        byteAt(6), byteAt(7), byteAt(8), byteAt(9), byteAt(10), byteAt(11),
        byteAt(12), byteAt(13), byteAt(14), byteAt(15));
}

bool constantTimeEquals(
    std::span<const std::uint8_t> left, std::span<const std::uint8_t> right) noexcept {
    if (left.size() != right.size()) {
        return false;
    }
    unsigned char different = 0;
    for (std::size_t index = 0; index < left.size(); ++index) {
        different |= static_cast<unsigned char>(left[index] ^ right[index]);
    }
    return different == 0;
}

std::string hexEncode(std::span<const std::uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string output;
    output.resize(bytes.size() * 2);
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        output[index * 2] = kHex[(bytes[index] >> 4) & 0x0F];
        output[index * 2 + 1] = kHex[bytes[index] & 0x0F];
    }
    return output;
}

Result<std::vector<std::uint8_t>> hexDecode(std::string_view text) {
    if ((text.size() % 2) != 0) {
        return Result<std::vector<std::uint8_t>>::failure("hex text has odd length");
    }
    const auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };

    std::vector<std::uint8_t> output(text.size() / 2);
    for (std::size_t index = 0; index < output.size(); ++index) {
        const int high = nibble(text[index * 2]);
        const int low = nibble(text[index * 2 + 1]);
        if (high < 0 || low < 0) {
            return Result<std::vector<std::uint8_t>>::failure("invalid hex character");
        }
        output[index] = static_cast<std::uint8_t>((high << 4) | low);
    }
    return output;
}

std::string base64Encode(std::span<const std::uint8_t> bytes) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string output;
    output.reserve(((bytes.size() + 2) / 3) * 4);

    std::size_t index = 0;
    while (index + 3 <= bytes.size()) {
        const std::uint32_t value =
            (static_cast<std::uint32_t>(bytes[index]) << 16) |
            (static_cast<std::uint32_t>(bytes[index + 1]) << 8) |
            static_cast<std::uint32_t>(bytes[index + 2]);
        output.push_back(kTable[(value >> 18) & 0x3F]);
        output.push_back(kTable[(value >> 12) & 0x3F]);
        output.push_back(kTable[(value >> 6) & 0x3F]);
        output.push_back(kTable[value & 0x3F]);
        index += 3;
    }

    const std::size_t remaining = bytes.size() - index;
    if (remaining == 1) {
        const std::uint32_t value = static_cast<std::uint32_t>(bytes[index]) << 16;
        output.push_back(kTable[(value >> 18) & 0x3F]);
        output.push_back(kTable[(value >> 12) & 0x3F]);
        output.append("==");
    } else if (remaining == 2) {
        const std::uint32_t value =
            (static_cast<std::uint32_t>(bytes[index]) << 16) |
            (static_cast<std::uint32_t>(bytes[index + 1]) << 8);
        output.push_back(kTable[(value >> 18) & 0x3F]);
        output.push_back(kTable[(value >> 12) & 0x3F]);
        output.push_back(kTable[(value >> 6) & 0x3F]);
        output.push_back('=');
    }
    return output;
}

Result<std::vector<std::uint8_t>> base64Decode(std::string_view text) {
    std::array<int, 256> table{};
    table.fill(-1);
    const std::string_view alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (std::size_t index = 0; index < alphabet.size(); ++index) {
        table[static_cast<unsigned char>(alphabet[index])] = static_cast<int>(index);
    }

    std::vector<std::uint8_t> output;
    output.reserve((text.size() / 4) * 3);
    std::uint32_t accumulator = 0;
    int bits = 0;
    for (char c : text) {
        if (c == '=') {
            break;
        }
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') {
            continue;
        }
        const int value = table[static_cast<unsigned char>(c)];
        if (value < 0) {
            return Result<std::vector<std::uint8_t>>::failure("invalid base64 character");
        }
        accumulator = (accumulator << 6) | static_cast<std::uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            output.push_back(static_cast<std::uint8_t>((accumulator >> bits) & 0xFF));
        }
    }
    return output;
}

std::string deriveClientAuthHash(std::string_view username, std::string_view password) {
    const std::string material =
        "RemoteAssist:v1:" + std::string(username) + ":" + std::string(password);
    const auto digest = sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(material.data()), material.size()));
    if (!digest) {
        return {};
    }
    return hexEncode(digest.value());
}

Result<std::string> dpapiProtect(std::string_view plaintext) {
    DATA_BLOB input{};
    input.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plaintext.data()));
    input.cbData = static_cast<DWORD>(plaintext.size());

    DATA_BLOB output{};
    if (::CryptProtectData(
            &input, L"RemoteAssist credential", nullptr, nullptr, nullptr,
            CRYPTPROTECT_UI_FORBIDDEN, &output) == FALSE) {
        return Result<std::string>::failure(fmt::format(
            "CryptProtectData failed: {}", ::GetLastError()));
    }

    std::string encoded = base64Encode(
        std::span<const std::uint8_t>(output.pbData, output.cbData));
    ::LocalFree(output.pbData);
    return encoded;
}

Result<std::string> dpapiUnprotect(std::string_view ciphertext) {
    const auto decoded = base64Decode(ciphertext);
    if (!decoded) {
        return Result<std::string>::failure(decoded.error());
    }

    DATA_BLOB input{};
    input.pbData = const_cast<BYTE*>(decoded.value().data());
    input.cbData = static_cast<DWORD>(decoded.value().size());

    DATA_BLOB output{};
    if (::CryptUnprotectData(
            &input, nullptr, nullptr, nullptr, nullptr,
            CRYPTPROTECT_UI_FORBIDDEN, &output) == FALSE) {
        return Result<std::string>::failure(fmt::format(
            "CryptUnprotectData failed: {}", ::GetLastError()));
    }

    std::string plaintext(reinterpret_cast<const char*>(output.pbData), output.cbData);
    ::LocalFree(output.pbData);
    return plaintext;
}

}  // namespace ra::common
