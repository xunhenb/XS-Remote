#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <asio/any_io_executor.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/strand.hpp>

#include "ra/common/Protocol.h"

namespace ra::server {

// 单个 TCP 信令连接。读循环、写队列和关闭操作都串行化在 strand 上。
class Connection final : public std::enable_shared_from_this<Connection> {
public:
    using CloseHandler = std::function<void(std::shared_ptr<Connection>)>;
    using MessageHandler =
        std::function<void(std::shared_ptr<Connection>, common::SignalFrame)>;

    Connection(asio::ip::tcp::socket socket, CloseHandler onClose,
               MessageHandler onMessage);
    ~Connection();

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    Connection(Connection&&) = delete;
    Connection& operator=(Connection&&) = delete;

    void start();
    void close();
    void send(common::SignalType type, std::string payload);

    [[nodiscard]] std::string remoteEndpoint() const;
    [[nodiscard]] std::string remoteIp() const;
    [[nodiscard]] std::uint64_t id() const noexcept { return m_id; }

private:
    void doReadHeader();
    void doReadPayload();
    void dispatchFrame(common::SignalFrame frame);
    void enqueueFrame(common::SignalType type, std::string payload);
    void sendError(std::string code, std::string message);
    void doWrite();
    void doClose();

    asio::ip::tcp::socket m_socket;
    asio::strand<asio::any_io_executor> m_strand;
    CloseHandler m_onClose;
    MessageHandler m_onMessage;
    std::string m_remoteEndpoint;
    std::string m_remoteIp;

    std::atomic_bool m_closed{false};
    bool m_reportedClose = false;

    std::array<std::byte, common::kSignalHeaderSize> m_header{};
    common::SignalHeader m_currentHeader{};
    std::vector<std::byte> m_payload;

    std::deque<std::vector<std::byte>> m_writeQueue;
    bool m_writing = false;

    std::uint64_t m_id = 0;
};

}  // namespace ra::server
