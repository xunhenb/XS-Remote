#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/signal_set.hpp>
#include <asio/steady_timer.hpp>
#include <nlohmann/json.hpp>

#include "ra/common/Models.h"
#include "ra/common/Paths.h"
#include "ra/common/Result.h"
#include "ra/server/AccountStore.h"
#include "ra/server/Connection.h"
#include "ra/server/RelayServer.h"
#include "ra/server/ServerOptions.h"

namespace ra::server {

class ServerApp {
public:
    ServerApp(ServerOptions options, common::AppPaths paths);
    ~ServerApp();

    ServerApp(const ServerApp&) = delete;
    ServerApp& operator=(const ServerApp&) = delete;

    [[nodiscard]] common::Result<void> start();
    void run();
    void requestStop();

    // 网页控制台用：状态快照与管理命令。都可以从非 io 线程调用。
    [[nodiscard]] nlohmann::json adminSnapshot() const;
    [[nodiscard]] std::string runAdminCommand(const std::string& command);

private:
    struct AuthState {
        std::string username;
        std::string deviceKey;
        std::string token;
        common::DeviceInfo device;
    };

    struct SessionState {
        std::string id;
        std::string controllerKey;
        std::string targetKey;
        std::string controllerUsername;
        std::string targetUsername;
        std::shared_ptr<Connection> controller;
        std::shared_ptr<Connection> target;
        common::DeviceInfo controllerDevice;
        common::DeviceInfo targetDevice;
        std::uint32_t relayToken = 0;
        bool active = false;
        bool forceRelay = false;
        std::chrono::steady_clock::time_point createdAt;
        std::string startedAt;
        std::shared_ptr<asio::steady_timer> pendingTimer;
    };

    void doAccept();
    void handleAccept(std::error_code error, asio::ip::tcp::socket socket);
    void handleFrame(std::shared_ptr<Connection> connection, common::SignalFrame frame);
    void onConnectionClosed(std::shared_ptr<Connection> connection);

    void handleRegister(std::shared_ptr<Connection> connection, const nlohmann::json& request);
    void handleLogin(std::shared_ptr<Connection> connection, const nlohmann::json& request);
    void handleHeartbeat(std::shared_ptr<Connection> connection, const nlohmann::json& request);
    void handleDeviceList(std::shared_ptr<Connection> connection);
    void handleDeviceUpdate(std::shared_ptr<Connection> connection, const nlohmann::json& request);
    void handleConnectReq(std::shared_ptr<Connection> connection, const nlohmann::json& request);
    void handleConnectResp(std::shared_ptr<Connection> connection, const nlohmann::json& request);
    void handleControl(std::shared_ptr<Connection> connection, const nlohmann::json& request);
    void handleDisconnect(std::shared_ptr<Connection> connection, const nlohmann::json& request);
    void handleAccountUpdate(std::shared_ptr<Connection> connection, const nlohmann::json& request);

    void sendJson(std::shared_ptr<Connection> connection, common::SignalType type,
                  const nlohmann::json& payload);
    void sendError(std::shared_ptr<Connection> connection, std::string code,
                   std::string message);
    void sendDevices(std::shared_ptr<Connection> connection, const AuthState& auth);

    [[nodiscard]] std::string deviceKey(
        std::string_view username, std::string_view deviceId) const;
    [[nodiscard]] std::optional<AuthState> authFor(Connection* connection) const;
    [[nodiscard]] common::Result<nlohmann::json> parseRequest(
        const common::SignalFrame& frame) const;
    [[nodiscard]] common::Result<nlohmann::json> buildDeviceList(
        std::string_view username) const;
    [[nodiscard]] std::optional<std::shared_ptr<Connection>> findDeviceConnection(
        std::string_view username, std::string_view deviceId) const;

    void broadcastDevices(std::string_view username);
    void markOfflineAndRemove(
        std::shared_ptr<Connection> connection,
        std::string_view reason);
    void endSession(const std::string& sessionId, std::string reason, bool notifyPeer);
    void endSessionsForConnection(Connection* connection, std::string_view reason);
    void finishSessionLog(
        const SessionState& session, std::string_view endedAt, std::string reason);
    void kickUser(std::string_view username, std::string reason);

    [[nodiscard]] std::uint32_t allocateRelayToken();
    void startSweepTimer();
    void sweepDevices(const std::error_code& error);
    void startAdminTimer();
    void pollAdminConsole(const std::error_code& error);
    [[nodiscard]] std::string executeAdminCommand(std::string_view command);

    void loadDevices();
    common::Result<void> saveDevices();
    void workerLoop();
    void shutdownOnIoThread();

    ServerOptions m_options;
    common::AppPaths m_paths;
    asio::io_context m_io;
    asio::executor_work_guard<asio::io_context::executor_type> m_workGuard;
    asio::ip::tcp::acceptor m_acceptor;
    asio::signal_set m_signals;
    asio::steady_timer m_sweepTimer;
    asio::steady_timer m_adminTimer;
    std::unique_ptr<RelayServer> m_relay;
    AccountStore m_accounts;

    mutable std::mutex m_stateMutex;
    std::mutex m_persistMutex;
    std::unordered_map<Connection*, AuthState> m_authByConnection;
    std::unordered_map<std::string, std::shared_ptr<Connection>> m_connectionsByDevice;
    std::unordered_map<std::string, common::DeviceInfo> m_devices;
    std::unordered_map<std::string, SessionState> m_sessions;
    std::unordered_set<std::shared_ptr<Connection>> m_connections;

    std::atomic_bool m_stopping{false};
    std::vector<std::thread> m_threads;
    std::string m_adminInput;
    std::uint16_t m_relayPort = 0;
    std::chrono::steady_clock::time_point m_startedAt;
    std::string m_startedAtIso;
};

}  // namespace ra::server
