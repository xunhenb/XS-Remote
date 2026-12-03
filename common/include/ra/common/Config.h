#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include "ra/common/Result.h"

namespace ra::common {

struct ClientConfig {
    std::string serverHost = "127.0.0.1";
    std::uint16_t serverPort = 8443;
    bool tlsEnabled = false;
    std::string tlsCaFile;
    std::string tlsServerName;
    bool tlsInsecure = false;

    std::string username;
    std::string deviceId;
    std::string deviceName;
    std::string rememberedPassword;
    bool rememberPassword = false;

    bool autoStart = false;
    bool minimizeToTray = false;
    bool closeToTray = true;

    bool forceRelay = false;
    std::uint16_t udpPortStart = 41000;
    std::uint16_t udpPortEnd = 41050;
    int maxBitrateMbps = 50;
    int jitterFrames = 1;

    int jpegQuality = 75;
    int fps = 30;
    int captureScalePercent = 100;

    std::string theme = "light";
    bool useBackground = false;
    int uiRevision = 0;
    std::string backgroundPath;
    float blurRadius = 12.0f;
    float overlayOpacity = 0.45f;
    std::uint32_t accentColor = 0x3B9EFF;

    bool requireConsent = true;
    std::string allowedIps;
    bool clipboardSync = true;
};

[[nodiscard]] Result<ClientConfig> loadClientConfig(const std::filesystem::path& path);
[[nodiscard]] Result<void> saveClientConfig(
    const std::filesystem::path& path, const ClientConfig& config);

}  // namespace ra::common
