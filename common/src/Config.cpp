#include "ra/common/Config.h"

#include <fstream>
#include <string>
#include <system_error>

#include <Windows.h>
#include <nlohmann/json.hpp>
#include <spdlog/fmt/fmt.h>

#include "ra/common/Crypto.h"

namespace ra::common {
namespace {

std::filesystem::path temporaryPathFor(const std::filesystem::path& path) {
    auto temporary = path;
    temporary += L".tmp";
    return temporary;
}

Result<void> replaceFileAtomically(
    const std::filesystem::path& temporary, const std::filesystem::path& target) {
    if (::MoveFileExW(
            temporary.c_str(), target.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
        return Result<void>::failure(fmt::format(
            "MoveFileExW('{}' -> '{}') failed: {}", temporary.string(), target.string(),
            ::GetLastError()));
    }
    return Result<void>{};
}

}  // namespace

Result<ClientConfig> loadClientConfig(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        return ClientConfig{};
    }

    try {
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            return Result<ClientConfig>::failure(
                "cannot open client config: " + path.string());
        }
        nlohmann::json json;
        input >> json;

        ClientConfig config;
        config.serverHost = json.value("serverHost", config.serverHost);
        config.serverPort = static_cast<std::uint16_t>(
            json.value("serverPort", static_cast<unsigned>(config.serverPort)));
        config.tlsEnabled = json.value("tlsEnabled", config.tlsEnabled);
        config.tlsCaFile = json.value("tlsCaFile", config.tlsCaFile);
        config.tlsServerName = json.value("tlsServerName", config.tlsServerName);
        config.tlsInsecure = json.value("tlsInsecure", config.tlsInsecure);
        config.username = json.value("username", config.username);
        config.deviceId = json.value("deviceId", config.deviceId);
        config.deviceName = json.value("deviceName", config.deviceName);
        config.rememberPassword = json.value("rememberPassword", config.rememberPassword);
        config.autoStart = json.value("autoStart", config.autoStart);
        config.minimizeToTray = json.value("minimizeToTray", config.minimizeToTray);
        config.closeToTray = json.value("closeToTray", config.closeToTray);
        config.forceRelay = json.value("forceRelay", config.forceRelay);
        config.udpPortStart = static_cast<std::uint16_t>(
            json.value("udpPortStart", static_cast<unsigned>(config.udpPortStart)));
        config.udpPortEnd = static_cast<std::uint16_t>(
            json.value("udpPortEnd", static_cast<unsigned>(config.udpPortEnd)));
        config.maxBitrateMbps = json.value("maxBitrateMbps", config.maxBitrateMbps);
        config.jitterFrames = json.value("jitterFrames", config.jitterFrames);
        config.jpegQuality = json.value("jpegQuality", config.jpegQuality);
        config.fps = json.value("fps", config.fps);
        config.captureScalePercent =
            json.value("captureScalePercent", config.captureScalePercent);
        config.theme = json.value("theme", config.theme);
        config.useBackground = json.value("useBackground", config.useBackground);
        config.uiRevision = json.value("uiRevision", config.uiRevision);
        config.backgroundPath = json.value("backgroundPath", config.backgroundPath);
        config.blurRadius = json.value("blurRadius", config.blurRadius);
        config.overlayOpacity = json.value("overlayOpacity", config.overlayOpacity);
        config.accentColor = json.value(
            "accentColor", static_cast<std::uint32_t>(config.accentColor));
        config.requireConsent = json.value("requireConsent", config.requireConsent);
        config.allowedIps = json.value("allowedIps", config.allowedIps);
        config.clipboardSync = json.value("clipboardSync", config.clipboardSync);

        if (config.rememberPassword) {
            const std::string protectedPassword =
                json.value("protectedPassword", std::string{});
            if (!protectedPassword.empty()) {
                const auto plaintext = dpapiUnprotect(protectedPassword);
                if (plaintext) {
                    config.rememberedPassword = plaintext.value();
                } else {
                    config.rememberPassword = false;
                }
            }
        }

        return config;
    } catch (const std::exception& ex) {
        return Result<ClientConfig>::failure(
            std::string("parse client config failed: ") + ex.what());
    }
}

Result<void> saveClientConfig(
    const std::filesystem::path& path, const ClientConfig& config) {
    try {
        nlohmann::json json;
        json["serverHost"] = config.serverHost;
        json["serverPort"] = config.serverPort;
        json["tlsEnabled"] = config.tlsEnabled;
        json["tlsCaFile"] = config.tlsCaFile;
        json["tlsServerName"] = config.tlsServerName;
        json["tlsInsecure"] = config.tlsInsecure;
        json["username"] = config.username;
        json["deviceId"] = config.deviceId;
        json["deviceName"] = config.deviceName;
        json["rememberPassword"] = config.rememberPassword;
        json["autoStart"] = config.autoStart;
        json["minimizeToTray"] = config.minimizeToTray;
        json["closeToTray"] = config.closeToTray;
        json["forceRelay"] = config.forceRelay;
        json["udpPortStart"] = config.udpPortStart;
        json["udpPortEnd"] = config.udpPortEnd;
        json["maxBitrateMbps"] = config.maxBitrateMbps;
        json["jitterFrames"] = config.jitterFrames;
        json["jpegQuality"] = config.jpegQuality;
        json["fps"] = config.fps;
        json["captureScalePercent"] = config.captureScalePercent;
        json["theme"] = config.theme;
        json["useBackground"] = config.useBackground;
        json["uiRevision"] = config.uiRevision;
        json["backgroundPath"] = config.backgroundPath;
        json["blurRadius"] = config.blurRadius;
        json["overlayOpacity"] = config.overlayOpacity;
        json["accentColor"] = config.accentColor;
        json["requireConsent"] = config.requireConsent;
        json["allowedIps"] = config.allowedIps;
        json["clipboardSync"] = config.clipboardSync;

        if (config.rememberPassword && !config.rememberedPassword.empty()) {
            const auto protectedPassword = dpapiProtect(config.rememberedPassword);
            if (!protectedPassword) {
                return Result<void>::failure(protectedPassword.error());
            }
            json["protectedPassword"] = protectedPassword.value();
        } else {
            json["protectedPassword"] = "";
        }

        std::error_code error;
        if (!path.parent_path().empty()) {
            std::filesystem::create_directories(path.parent_path(), error);
            if (error) {
                return Result<void>::failure(
                    "cannot create config directory: " + error.message());
            }
        }

        const auto temporary = temporaryPathFor(path);
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) {
                return Result<void>::failure(
                    "cannot open temporary config: " + temporary.string());
            }
            output << json.dump(2);
            output.flush();
            if (!output) {
                return Result<void>::failure("cannot write temporary config");
            }
        }
        return replaceFileAtomically(temporary, path);
    } catch (const std::exception& ex) {
        return Result<void>::failure(
            std::string("save client config failed: ") + ex.what());
    }
}

}  // namespace ra::common
