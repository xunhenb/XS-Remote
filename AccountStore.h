#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "ra/common/Models.h"
#include "ra/common/Result.h"

namespace ra::server {

struct UserRecord {
    std::string id;
    std::string username;
    std::string email;
    std::string nickname;
    std::string pwdSalt;
    std::string pwdHash;
    bool disabled = false;
    std::string createdAt;
    std::string lastLoginAt;
};

struct SessionLogRecord {
    std::string id;
    std::string controllerUser;
    std::string controllerDevice;
    std::string targetUser;
    std::string targetDevice;
    std::string startedAt;
    std::string endedAt;
    bool relay = false;
    std::string reason;
};

// accounts.json 的唯一读写入口。所有 public 方法线程安全；写盘为
// 先写 .tmp 再 MoveFileEx 原子替换，并通过 .lock 文件做跨进程互斥。
class AccountStore {
public:
    explicit AccountStore(std::filesystem::path path);
    ~AccountStore() = default;

    AccountStore(const AccountStore&) = delete;
    AccountStore& operator=(const AccountStore&) = delete;

    [[nodiscard]] common::Result<void> load();

    [[nodiscard]] common::Result<UserRecord> registerUser(
        std::string username, std::string email, std::string authHash,
        std::string nickname);
    [[nodiscard]] common::Result<UserRecord> authenticate(
        std::string_view username, std::string_view authHash);
    [[nodiscard]] common::Result<void> changePassword(
        std::string_view username, std::string_view oldAuthHash,
        std::string_view newAuthHash);
    [[nodiscard]] common::Result<void> resetPassword(
        std::string_view username, std::string_view newAuthHash);
    [[nodiscard]] common::Result<void> updateEmail(
        std::string_view username, std::string_view email);
    [[nodiscard]] common::Result<void> updateNickname(
        std::string_view username, std::string_view nickname);
    [[nodiscard]] common::Result<void> setDisabled(
        std::string_view username, bool disabled);
    [[nodiscard]] common::Result<void> deleteUser(std::string_view username);

    [[nodiscard]] common::Result<std::vector<UserRecord>> listUsers() const;
    [[nodiscard]] common::Result<std::optional<UserRecord>> findUser(
        std::string_view username) const;

    [[nodiscard]] common::Result<void> appendSessionLog(const SessionLogRecord& record);
    [[nodiscard]] common::Result<std::vector<SessionLogRecord>> listSessionLogs() const;

private:
    [[nodiscard]] common::Result<void> saveLocked();
    [[nodiscard]] static std::string makeSaltHex();
    [[nodiscard]] static std::string makePasswordHash(
        std::string_view authHash, std::string_view saltHex);

    std::filesystem::path m_path;
    mutable std::mutex m_mutex;
    std::vector<UserRecord> m_users;
    std::vector<SessionLogRecord> m_sessions;
    bool m_loaded = false;
};

}  // namespace ra::server
