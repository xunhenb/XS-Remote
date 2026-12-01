#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace ra::common {

struct DeviceInfo {
    std::string deviceId;
    std::string name;
    std::string os;
    std::string lanIp;
    std::string publicIp;
    std::uint16_t udpPort = 0;
    std::uint16_t filePort = 0;
    bool online = false;
    std::int64_t lastSeenMs = 0;
};

struct UserInfo {
    std::string id;
    std::string username;
    std::string nickname;
    std::string email;
};

struct PeerCandidate {
    std::string ip;
    std::uint16_t port = 0;
    std::string kind = "host";
};

inline void to_json(nlohmann::json& json, const DeviceInfo& device) {
    json = nlohmann::json{
        {"deviceId", device.deviceId},
        {"name", device.name},
        {"os", device.os},
        {"lanIp", device.lanIp},
        {"publicIp", device.publicIp},
        {"udpPort", device.udpPort},
        {"filePort", device.filePort},
        {"online", device.online},
        {"lastSeenMs", device.lastSeenMs},
    };
}

inline void from_json(const nlohmann::json& json, DeviceInfo& device) {
    device.deviceId = json.value("deviceId", std::string{});
    device.name = json.value("name", std::string{});
    device.os = json.value("os", std::string{});
    device.lanIp = json.value("lanIp", std::string{});
    device.publicIp = json.value("publicIp", std::string{});
    device.udpPort = static_cast<std::uint16_t>(
        json.value("udpPort", static_cast<unsigned>(device.udpPort)));
    device.filePort = static_cast<std::uint16_t>(
        json.value("filePort", static_cast<unsigned>(device.filePort)));
    device.online = json.value("online", device.online);
    device.lastSeenMs = json.value("lastSeenMs", device.lastSeenMs);
}

inline void to_json(nlohmann::json& json, const UserInfo& user) {
    json = nlohmann::json{
        {"id", user.id},
        {"username", user.username},
        {"nickname", user.nickname},
        {"email", user.email},
    };
}

inline void from_json(const nlohmann::json& json, UserInfo& user) {
    user.id = json.value("id", std::string{});
    user.username = json.value("username", std::string{});
    user.nickname = json.value("nickname", std::string{});
    user.email = json.value("email", std::string{});
}

inline void to_json(nlohmann::json& json, const PeerCandidate& candidate) {
    json = nlohmann::json{
        {"ip", candidate.ip},
        {"port", candidate.port},
        {"kind", candidate.kind},
    };
}

inline void from_json(const nlohmann::json& json, PeerCandidate& candidate) {
    candidate.ip = json.value("ip", std::string{});
    candidate.port = static_cast<std::uint16_t>(
        json.value("port", static_cast<unsigned>(candidate.port)));
    candidate.kind = json.value("kind", std::string{"host"});
}

}  // namespace ra::common
