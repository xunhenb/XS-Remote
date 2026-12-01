#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include <asio/io_context.hpp>
#include <asio/ip/udp.hpp>
#include <asio/steady_timer.hpp>

#include "ra/common/Result.h"

namespace ra::server {

// UDP 纯字节中继：每个会话用随机 32-bit token 标识，服务端只在两个
// 已学习到的 UDP 端点之间转发，不解析视频/输入内容。
class RelayServer {
public:
    explicit RelayServer(asio::io_context& io);
    ~RelayServer();

    RelayServer(const RelayServer&) = delete;
    RelayServer& operator=(const RelayServer&) = delete;

    [[nodiscard]] common::Result<void> start(std::uint16_t port);
    void stop();

    void addToken(std::uint32_t token);
    void removeToken(std::uint32_t token);
    [[nodiscard]] std::uint16_t port() const noexcept { return m_port; }

private:
    struct RelayPair {
        std::optional<asio::ip::udp::endpoint> first;
        std::optional<asio::ip::udp::endpoint> second;
    };

    void doReceive();
    void handleReceive(
        const std::error_code& error, std::size_t bytes,
        asio::ip::udp::endpoint sender);

    asio::io_context& m_io;
    asio::ip::udp::socket m_socket;
    asio::ip::udp::endpoint m_remotePlaceholder;
    std::array<std::uint8_t, 2048> m_receiveBuffer{};
    std::uint16_t m_port = 0;
    std::mutex m_mutex;
    std::unordered_map<std::uint32_t, RelayPair> m_pairs;
};

}  // namespace ra::server
