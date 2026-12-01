#include "ra/server/AccountStore.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <ctime>
#include <fstream>
#include <system_error>
#include <unordered_set>

#include <Windows.h>
#include <nlohmann/json.hpp>
#include <spdlog/fmt/fmt.h>

#include "ra/common/Crypto.h"

namespace ra::server {
namespace {

std::string utcNowIso8601() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
    ::gmtime_s(&utc, &time);
    char buffer[32]{};
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return buffer;
}

bool validUsername(std::string_view username) {
    if (username.size() < 4 || username.size() > 32) {
        return false;
    }
    return std::all_of(username.begin(), username.end(), [](unsigned char c) {
        return std::isalnum(c) != 0 || c == '_';
    });
}

bool validEmail(std::string_view email) {
    if (email.empty() || email.size() > 128) {
        return false;
    }
    const auto at = email.find('@');
    return at != std::string_view::npos && at > 0 && at + 1 < email.size() &&
           email.find('.', at + 1) != std::string_view::npos;
}

class FileLock {
public:
    explicit FileLock(const std::filesystem::path& path) {
        m_handle = ::CreateFileW(
            path.c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (m_handle != INVALID_HANDLE_VALUE) {
            OVERLAPPED overlapped{};
            m_locked = ::LockFileEx(
                            m_handle, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &overlapped) != FALSE;
        }
    }

    ~FileLock() {
        if (m_handle != INVALID_HANDLE_VALUE) {
            if (m_locked) {
                OVERLAPPED overlapped{};
                ::UnlockFileEx(m_handle, 0, 1, 0, &overlapped);
            }
            ::CloseHandle(m_handle);
        }
    }

    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

    [[nodiscard]] bool acquired() const noexcept { return m_locked; }

private:
    HANDLE m_handle = INVALID_HANDLE_VALUE;
    bool m_locked = false;
};

nlohmann::json userToJson(const UserRecord& user) {
    return nlohmann::json{
        {"id", user.id},
        {"username", user.username},
        {"email", user.email},
        {"nickname", user.nickname},
        {"pwdSalt", user.pwdSalt},
        {"pwdHash", user.pwdHash},
        {"disabled", user.disabled},
        {"createdAt", user.createdAt},
        {"lastLoginAt", user.lastLoginAt},
    };
}

UserRecord userFromJson(const nlohmann::json& json) {
    UserRecord user;
    user.id = json.value("id", std::string{});
    user.username = json.value("username", std::string{});
    user.email = json.value("email", std::string{});
    user.nickname = json.value("nickname", std::string{});
    user.pwdSalt = json.value("pwdSalt", std::string{});
    user.pwdHash = json.value("pwdHash", std::string{});
    user.disabled = json.value("disabled", false);
    user.createdAt = json.value("createdAt", std::string{});
    user.lastLoginAt = json.value("lastLoginAt", std::string{});
    return user;
}

nlohmann::json sessionToJson(const SessionLogRecord& session) {
    return nlohmann::json{
        {"id", session.id},
        {"controllerUser", session.controllerUser},
        {"controllerDevice", session.controllerDevice},
        {"targetUser", session.targetUser},
        {"targetDevice", session.targetDevice},
        {"startedAt", session.startedAt},
        {"endedAt", session.endedAt},
        {"relay", session.relay},
        {"reason", session.reason},
    };
}

SessionLogRecord sessionFromJson(const nlohmann::json& json) {
    SessionLogRecord session;
    session.id = json.value("id", std::string{});
    session.controllerUser = json.value("controllerUser", std::string{});
    session.controllerDevice = json.value("controllerDevice", std::string{});
    session.targetUser = json.value("targetUser", std::string{});
    session.targetDevice = json.value("targetDevice", std::string{});
    session.startedAt = json.value("startedAt", std::string{});
    session.endedAt = json.value("endedAt", std::string{});
    session.relay = json.value("relay", false);
    session.reason = json.value("reason", std::string{});
    return session;
}

}  // namespace

AccountStore::AccountStore(std::filesystem::path path) : m_path(std::move(path)) {}

common::Result<void> AccountStore::load() {
    const std::scoped_lock lock(m_mutex);
    m_users.clear();
    m_sessions.clear();

    std::error_code error;
    if (!std::filesystem::exists(m_path, error)) {
        m_loaded = true;
        return saveLocked();
    }

    try {
        std::ifstream input(m_path, std::ios::binary);
        if (!input) {
            return common::Result<void>::failure(
                "cannot open account store: " + m_path.string());
        }
        nlohmann::json json;
        input >> json;
        for (const auto& item : json.value("users", nlohmann::json::array())) {
            m_users.push_back(userFromJson(item));
        }
        for (const auto& item : json.value("sessions", nlohmann::json::array())) {
            m_sessions.push_back(sessionFromJson(item));
        }
    } catch (const std::exception& ex) {
        return common::Result<void>::failure(
            std::string("parse accounts.json failed: ") + ex.what());
    }

    m_loaded = true;
    return common::Result<void>{};
}

std::string AccountStore::makeSaltHex() {
    const auto salt = common::randomSalt();
    if (!salt) {
        return {};
    }
    return common::hexEncode(salt.value());
}

std::string AccountStore::makePasswordHash(
    std::string_view authHash, std::string_view saltHex) {
    const auto saltBytes = common::hexDecode(saltHex);
    if (!saltBytes || saltBytes.value().empty() || authHash.empty()) {
        return {};
    }
    const auto hash = common::pbkdf2Sha256(
        authHash, saltBytes.value(), common::kPasswordIterations, common::kSha256Bytes);
    return hash ? common::hexEncode(hash.value()) : std::string{};
}

common::Result<UserRecord> AccountStore::registerUser(
    std::string username, std::string email, std::string authHash,
    std::string nickname) {
    if (!validUsername(username)) {
        return common::Result<UserRecord>::failure(
            "username must be 4-32 characters of letters, digits or underscore");
    }
    if (!validEmail(email)) {
        return common::Result<UserRecord>::failure("invalid email address");
    }
    if (authHash.size() != 64) {
        return common::Result<UserRecord>::failure("invalid password verifier");
    }

    const std::scoped_lock lock(m_mutex);
    if (std::any_of(m_users.begin(), m_users.end(), [&](const UserRecord& user) {
            return user.username == username;
        })) {
        return common::Result<UserRecord>::failure("username already exists");
    }

    UserRecord user;
    user.id = common::randomUuid();
    user.username = std::move(username);
    user.email = std::move(email);
    user.nickname = nickname.empty() ? user.username : std::move(nickname);
    user.pwdSalt = makeSaltHex();
    if (user.pwdSalt.empty()) {
        return common::Result<UserRecord>::failure("cannot generate password salt");
    }
    user.pwdHash = makePasswordHash(authHash, user.pwdSalt);
    if (user.pwdHash.empty()) {
        return common::Result<UserRecord>::failure("cannot derive password hash");
    }
    user.createdAt = utcNowIso8601();
    user.lastLoginAt.clear();
    m_users.push_back(user);

    const auto saved = saveLocked();
    if (!saved) {
        m_users.pop_back();
        return common::Result<UserRecord>::failure(saved.error());
    }
    return user;
}

common::Result<UserRecord> AccountStore::authenticate(
    std::string_view username, std::string_view authHash) {
    const std::scoped_lock lock(m_mutex);
    const auto iterator = std::find_if(
        m_users.begin(), m_users.end(),
        [&](const UserRecord& user) { return user.username == username; });
    if (iterator == m_users.end()) {
        return common::Result<UserRecord>::failure("invalid username or password");
    }
    if (iterator->disabled) {
        return common::Result<UserRecord>::failure("account is disabled");
    }

    const std::string computed = makePasswordHash(authHash, iterator->pwdSalt);
    const auto expected = common::hexDecode(iterator->pwdHash);
    const auto actual = common::hexDecode(computed);
    if (!expected || !actual ||
        !common::constantTimeEquals(expected.value(), actual.value())) {
        return common::Result<UserRecord>::failure("invalid username or password");
    }

    iterator->lastLoginAt = utcNowIso8601();
    const auto saved = saveLocked();
    if (!saved) {
        return common::Result<UserRecord>::failure(saved.error());
    }
    return *iterator;
}

common::Result<void> AccountStore::changePassword(
    std::string_view username, std::string_view oldAuthHash,
    std::string_view newAuthHash) {
    if (newAuthHash.size() != 64) {
        return common::Result<void>::failure("invalid new password verifier");
    }
    const std::scoped_lock lock(m_mutex);
    const auto iterator = std::find_if(
        m_users.begin(), m_users.end(),
        [&](const UserRecord& user) { return user.username == username; });
    if (iterator == m_users.end()) {
        return common::Result<void>::failure("user not found");
    }

    const std::string computedOld = makePasswordHash(oldAuthHash, iterator->pwdSalt);
    const auto expected = common::hexDecode(iterator->pwdHash);
    const auto actual = common::hexDecode(computedOld);
    if (!expected || !actual ||
        !common::constantTimeEquals(expected.value(), actual.value())) {
        return common::Result<void>::failure("old password is incorrect");
    }

    iterator->pwdSalt = makeSaltHex();
    iterator->pwdHash = makePasswordHash(newAuthHash, iterator->pwdSalt);
    if (iterator->pwdSalt.empty() || iterator->pwdHash.empty()) {
        return common::Result<void>::failure("cannot rehash password");
    }
    return saveLocked();
}

common::Result<void> AccountStore::resetPassword(
    std::string_view username, std::string_view newAuthHash) {
    if (newAuthHash.size() != 64) {
        return common::Result<void>::failure("invalid password verifier");
    }
    const std::scoped_lock lock(m_mutex);
    const auto iterator = std::find_if(
        m_users.begin(), m_users.end(),
        [&](const UserRecord& user) { return user.username == username; });
    if (iterator == m_users.end()) {
        return common::Result<void>::failure("user not found");
    }
    iterator->pwdSalt = makeSaltHex();
    iterator->pwdHash = makePasswordHash(newAuthHash, iterator->pwdSalt);
    if (iterator->pwdSalt.empty() || iterator->pwdHash.empty()) {
        return common::Result<void>::failure("cannot rehash password");
    }
    return saveLocked();
}

common::Result<void> AccountStore::updateEmail(
    std::string_view username, std::string_view email) {
    if (!validEmail(email)) {
        return common::Result<void>::failure("invalid email address");
    }
    const std::scoped_lock lock(m_mutex);
    const auto iterator = std::find_if(
        m_users.begin(), m_users.end(),
        [&](const UserRecord& user) { return user.username == username; });
    if (iterator == m_users.end()) {
        return common::Result<void>::failure("user not found");
    }
    iterator->email = email;
    return saveLocked();
}

common::Result<void> AccountStore::updateNickname(
    std::string_view username, std::string_view nickname) {
    if (nickname.empty() || nickname.size() > 32) {
        return common::Result<void>::failure("nickname must be 1-32 characters");
    }
    const std::scoped_lock lock(m_mutex);
    const auto iterator = std::find_if(
        m_users.begin(), m_users.end(),
        [&](const UserRecord& user) { return user.username == username; });
    if (iterator == m_users.end()) {
        return common::Result<void>::failure("user not found");
    }
    iterator->nickname = nickname;
    return saveLocked();
}

common::Result<void> AccountStore::setDisabled(
    std::string_view username, bool disabled) {
    const std::scoped_lock lock(m_mutex);
    const auto iterator = std::find_if(
        m_users.begin(), m_users.end(),
        [&](const UserRecord& user) { return user.username == username; });
    if (iterator == m_users.end()) {
        return common::Result<void>::failure("user not found");
    }
    iterator->disabled = disabled;
    return saveLocked();
}

common::Result<void> AccountStore::deleteUser(std::string_view username) {
    const std::scoped_lock lock(m_mutex);
    const auto before = m_users.size();
    m_users.erase(
        std::remove_if(m_users.begin(), m_users.end(),
                       [&](const UserRecord& user) { return user.username == username; }),
        m_users.end());
    if (m_users.size() == before) {
        return common::Result<void>::failure("user not found");
    }
    return saveLocked();
}

common::Result<std::vector<UserRecord>> AccountStore::listUsers() const {
    const std::scoped_lock lock(m_mutex);
    return m_users;
}

common::Result<std::optional<UserRecord>> AccountStore::findUser(
    std::string_view username) const {
    const std::scoped_lock lock(m_mutex);
    const auto iterator = std::find_if(
        m_users.begin(), m_users.end(),
        [&](const UserRecord& user) { return user.username == username; });
    if (iterator == m_users.end()) {
        return std::optional<UserRecord>{};
    }
    return std::optional<UserRecord>{*iterator};
}

common::Result<void> AccountStore::appendSessionLog(const SessionLogRecord& record) {
    const std::scoped_lock lock(m_mutex);
    m_sessions.push_back(record);
    if (m_sessions.size() > 20000) {
        m_sessions.erase(m_sessions.begin(), m_sessions.begin() + 5000);
    }
    return saveLocked();
}

common::Result<std::vector<SessionLogRecord>> AccountStore::listSessionLogs() const {
    const std::scoped_lock lock(m_mutex);
    return m_sessions;
}

common::Result<void> AccountStore::saveLocked() {
    FileLock lock(m_path.string() + ".lock");
    if (!lock.acquired()) {
        return common::Result<void>::failure("cannot lock accounts.json.lock");
    }

    try {
        nlohmann::json json;
        json["users"] = nlohmann::json::array();
        for (const auto& user : m_users) {
            json["users"].push_back(userToJson(user));
        }
        json["sessions"] = nlohmann::json::array();
        for (const auto& session : m_sessions) {
            json["sessions"].push_back(sessionToJson(session));
        }

        std::error_code error;
        std::filesystem::create_directories(m_path.parent_path(), error);
        if (error) {
            return common::Result<void>::failure(
                "cannot create account directory: " + error.message());
        }

        auto temporary = m_path;
        temporary += L".tmp";
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) {
                return common::Result<void>::failure(
                    "cannot write accounts.json.tmp");
            }
            output << json.dump(2);
            output.flush();
            if (!output) {
                return common::Result<void>::failure(
                    "write accounts.json.tmp failed");
            }
        }

        if (::MoveFileExW(
                temporary.c_str(), m_path.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
            return common::Result<void>::failure(fmt::format(
                "MoveFileExW accounts.json failed: {}", ::GetLastError()));
        }
        return common::Result<void>{};
    } catch (const std::exception& ex) {
        return common::Result<void>::failure(
            std::string("save accounts.json failed: ") + ex.what());
    }
}

}  // namespace ra::server
