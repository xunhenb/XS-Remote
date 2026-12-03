#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>

#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <nlohmann/json.hpp>

#include "ra/common/Result.h"

namespace ra::server {

// 服务端自带的网页控制台：极小的 HTTP/1.1 服务，只在回调里读写 ServerApp。
// 默认只绑 127.0.0.1；绑到公网地址时必须给 --admin-token，否则拒绝启动。
class AdminHttpServer {
public:
    using StatusProvider = std::function<nlohmann::json()>;
    using CommandHandler = std::function<std::string(const std::string&)>;
    using StopHandler = std::function<void()>;
    using LogProvider = std::function<std::string(std::size_t)>;

    AdminHttpServer(std::string bindAddress, std::uint16_t port, std::string token);
    ~AdminHttpServer();

    AdminHttpServer(const AdminHttpServer&) = delete;
    AdminHttpServer& operator=(const AdminHttpServer&) = delete;

    void setHandlers(StatusProvider status, CommandHandler command, StopHandler stop,
                     LogProvider logs);

    [[nodiscard]] common::Result<void> start();
    void stop();

    [[nodiscard]] std::uint16_t port() const noexcept { return m_port; }
    [[nodiscard]] const std::string& token() const noexcept { return m_token; }
    [[nodiscard]] bool requiresToken() const noexcept { return !m_token.empty(); }

private:
    struct Session;

    void acceptLoop();
    void handleSession(std::shared_ptr<Session> session);
    void dispatch(const std::shared_ptr<Session>& session);

    // 认证失败限流：同一来源 60 秒内失败 12 次后拒绝一段时间。
    [[nodiscard]] bool authBlocked(const std::string& peer);
    void recordAuthFailure(const std::string& peer);
    void clearAuthFailures(const std::string& peer);

    std::string m_bindAddress;
    std::uint16_t m_port = 0;
    std::string m_token;

    StatusProvider m_status;
    CommandHandler m_command;
    StopHandler m_stop;
    LogProvider m_logs;

    std::map<std::string, std::deque<std::chrono::steady_clock::time_point>>
        m_authFailures;

    asio::io_context m_io;
    asio::ip::tcp::acceptor m_acceptor;
    std::thread m_thread;
    bool m_running = false;
};

}  // namespace ra::server
