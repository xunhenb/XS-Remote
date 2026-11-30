#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/steady_timer.hpp>
#include <nlohmann/json.hpp>

#include "ra/common/Protocol.h"
#include "ra/common/Result.h"

namespace ra::client {

struct NetworkEvent {
    enum class Kind {
        Connected,
        Disconnected,
        Message,
        Error,
    };

    Kind kind = Kind::Message;
    common::SignalType type = common::SignalType::Error;
    nlohmann::json payload;
    std::string message;
};

// 独立 asio 线程上的信令客户端。UI 线程只投递命令和消费事件队列，
// 不直接触碰 socket。
class NetworkClient {
public:
    using EventHandler = std::function<void(NetworkEvent)>;

    NetworkClient();
    ~NetworkClient();

    NetworkClient(const NetworkClient&) = delete;
    NetworkClient& operator=(const NetworkClient&) = delete;

    void setEventHandler(EventHandler handler);
    void connectTo(std::string host, std::uint16_t port);
    void disconnect();
    void send(common::SignalType type, const nlohmann::json& payload);
    void stop();

    [[nodiscard]] bool isConnected() const noexcept {
        return m_connected.load(std::memory_order_relaxed);
    }

private:
    void run();
    void doResolve(std::string host, std::uint16_t port);
    void doConnect();
    void doReadHeader();
    void doReadPayload();
    void doWrite();
    void closeSocket(std::string reason, bool emitEvent);
    void emit(NetworkEvent event);
    void postClose(std::string reason, bool emitEvent);

    asio::io_context m_io;
    asio::executor_work_guard<asio::io_context::executor_type> m_workGuard;
    asio::ip::tcp::socket m_socket;
    asio::ip::tcp::resolver m_resolver;

    std::thread m_thread;
    std::atomic_bool m_stopping{false};
    std::atomic_bool m_connected{false};
    std::atomic_bool m_connecting{false};

    mutable std::mutex m_handlerMutex;
    EventHandler m_eventHandler;

    std::vector<std::byte> m_readBuffer;
    common::SignalHeader m_pendingHeader{};
    std::deque<std::shared_ptr<std::vector<std::byte>>> m_writeQueue;
    bool m_writing = false;
};

}  // namespace ra::client
