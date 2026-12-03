#include "ra/server/Connection.h"

#include <chrono>
#include <exception>
#include <span>
#include <string_view>
#include <utility>

#include <asio/bind_executor.hpp>
#include <asio/buffer.hpp>
#include <asio/error.hpp>
#include <asio/post.hpp>
#include <asio/read.hpp>
#include <asio/write.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

namespace ra::server {
namespace {

std::atomic<std::uint64_t> g_nextConnectionId{1};

std::int64_t unixTimeMilliseconds() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

}  // namespace

Connection::Connection(asio::ip::tcp::socket socket, CloseHandler onClose,
                           MessageHandler onMessage)
    : m_socket(std::move(socket)),
      m_strand(asio::make_strand(m_socket.get_executor())),
      m_onClose(std::move(onClose)),
      m_onMessage(std::move(onMessage)),
      m_id(g_nextConnectionId.fetch_add(1, std::memory_order_relaxed)) {
    std::error_code error;
    const auto endpoint = m_socket.remote_endpoint(error);
    if (error) {
        m_remoteEndpoint = "unknown";
        m_remoteIp = "unknown";
    } else {
        m_remoteIp = endpoint.address().to_string();
        m_remoteEndpoint = fmt::format("{}:{}", m_remoteIp, endpoint.port());
    }
}

Connection::~Connection() {
    if (!m_closed.exchange(true)) {
        std::error_code ignored;
        m_socket.close(ignored);
    }
    spdlog::debug("connection object destroyed: id={} peer={}", m_id, m_remoteEndpoint);
}

void Connection::start() {
    if (m_closed.load(std::memory_order_relaxed)) {
        return;
    }

    std::error_code error;
    m_socket.set_option(asio::ip::tcp::no_delay(true), error);
    if (error) {
        spdlog::warn("failed to set TCP_NODELAY for {}: {}", m_remoteEndpoint, error.message());
    }

    error.clear();
    m_socket.set_option(asio::socket_base::keep_alive(true), error);
    if (error) {
        spdlog::warn("failed to enable SO_KEEPALIVE for {}: {}", m_remoteEndpoint, error.message());
    }

    auto self = shared_from_this();
    asio::post(m_strand, [self]() { self->doReadHeader(); });
}

void Connection::close() {
    if (m_closed.load(std::memory_order_relaxed)) {
        return;
    }

    auto self = shared_from_this();
    asio::post(m_strand, [self]() { self->doClose(); });
}

std::string Connection::remoteEndpoint() const {
    return m_remoteEndpoint;
}

std::string Connection::remoteIp() const {
    return m_remoteIp;
}

void Connection::send(common::SignalType type, std::string payload) {
    enqueueFrame(type, std::move(payload));
}

void Connection::doReadHeader() {
    if (m_closed.load(std::memory_order_relaxed)) {
        return;
    }

    m_header.fill(std::byte{0});
    auto self = shared_from_this();
    asio::async_read(
        m_socket, asio::buffer(m_header.data(), m_header.size()),
        asio::bind_executor(
            m_strand,
            [self](const std::error_code& error, std::size_t transferred) {
                if (error) {
                    if (error != asio::error::eof &&
                        error != asio::error::operation_aborted) {
                        spdlog::warn("read header failed for {}: {}",
                                     self->m_remoteEndpoint, error.message());
                    }
                    self->doClose();
                    return;
                }

                if (transferred != common::kSignalHeaderSize) {
                    spdlog::warn("short signal header from {}: {} bytes",
                                 self->m_remoteEndpoint, transferred);
                    self->doClose();
                    return;
                }

                const auto decoded = common::decodeSignalHeader(
                    std::span<const std::byte, common::kSignalHeaderSize>(self->m_header));
                if (!decoded) {
                    spdlog::warn("invalid signal header from {}: {}",
                                 self->m_remoteEndpoint, decoded.error());
                    self->doClose();
                    return;
                }

                self->m_currentHeader = decoded.value();
                if (self->m_currentHeader.payloadLength == 0) {
                    try {
                        self->dispatchFrame(common::SignalFrame{
                            self->m_currentHeader.type, std::string{}});
                    } catch (const std::exception& ex) {
                        spdlog::error("dispatch zero-length frame failed: {}", ex.what());
                    }
                    if (!self->m_closed.load(std::memory_order_relaxed)) {
                        self->doReadHeader();
                    }
                    return;
                }

                try {
                    self->m_payload.resize(self->m_currentHeader.payloadLength);
                } catch (const std::exception& ex) {
                    spdlog::error("cannot allocate {} byte payload for {}: {}",
                                  self->m_currentHeader.payloadLength,
                                  self->m_remoteEndpoint, ex.what());
                    self->doClose();
                    return;
                }
                self->doReadPayload();
            }));
}

void Connection::doReadPayload() {
    if (m_closed.load(std::memory_order_relaxed)) {
        return;
    }

    auto self = shared_from_this();
    asio::async_read(
        m_socket, asio::buffer(m_payload.data(), m_payload.size()),
        asio::bind_executor(
            m_strand,
            [self](const std::error_code& error, std::size_t transferred) {
                if (error) {
                    if (error != asio::error::eof &&
                        error != asio::error::operation_aborted) {
                        spdlog::warn("read payload failed for {}: {}",
                                     self->m_remoteEndpoint, error.message());
                    }
                    self->doClose();
                    return;
                }

                if (transferred != self->m_currentHeader.payloadLength) {
                    spdlog::warn("short signal payload from {}: {} bytes",
                                 self->m_remoteEndpoint, transferred);
                    self->doClose();
                    return;
                }

                try {
                    std::string payload;
                    if (!self->m_payload.empty()) {
                        payload.assign(
                            reinterpret_cast<const char*>(self->m_payload.data()),
                            self->m_payload.size());
                    }
                    self->dispatchFrame(common::SignalFrame{
                        self->m_currentHeader.type, std::move(payload)});
                } catch (const std::exception& ex) {
                    spdlog::error("dispatch frame failed for {}: {}",
                                  self->m_remoteEndpoint, ex.what());
                    self->sendError("internal_error", "failed to process signal frame");
                }

                if (!self->m_closed.load(std::memory_order_relaxed)) {
                    self->doReadHeader();
                }
            }));
}

void Connection::dispatchFrame(common::SignalFrame frame) {
    if (m_closed.load(std::memory_order_relaxed)) {
        return;
    }
    if (m_onMessage) {
        m_onMessage(shared_from_this(), std::move(frame));
    } else {
        sendError("server_error", "no message handler installed");
    }
}

void Connection::enqueueFrame(common::SignalType type, std::string payload) {
    if (m_closed.load(std::memory_order_relaxed)) {
        return;
    }

    auto bytes = common::encodeSignalFrame(type, payload);
    if (bytes.empty()) {
        spdlog::error("refusing to send oversized {} frame", common::signalTypeName(type));
        return;
    }

    auto self = shared_from_this();
    asio::post(
        m_strand,
        [self, bytes = std::move(bytes)]() mutable {
            if (self->m_closed.load(std::memory_order_relaxed)) {
                return;
            }
            self->m_writeQueue.push_back(std::move(bytes));
            if (!self->m_writing) {
                self->doWrite();
            }
        });
}

void Connection::sendError(std::string code, std::string message) {
    const nlohmann::json payload{
        {"code", std::move(code)},
        {"message", std::move(message)},
    };
    enqueueFrame(common::SignalType::Error, payload.dump());
}

void Connection::doWrite() {
    if (m_closed.load(std::memory_order_relaxed) || m_writeQueue.empty()) {
        m_writing = false;
        return;
    }

    m_writing = true;
    auto self = shared_from_this();
    asio::async_write(
        m_socket,
        asio::buffer(m_writeQueue.front().data(), m_writeQueue.front().size()),
        asio::bind_executor(
            m_strand,
            [self](const std::error_code& error, std::size_t /*transferred*/) {
                if (error) {
                    if (error != asio::error::operation_aborted) {
                        spdlog::warn("write failed for {}: {}",
                                     self->m_remoteEndpoint, error.message());
                    }
                    self->doClose();
                    return;
                }

                if (self->m_writeQueue.empty()) {
                    spdlog::error("write completion with empty queue: id={}", self->m_id);
                    self->m_writing = false;
                    self->doClose();
                    return;
                }
                self->m_writeQueue.pop_front();
                self->m_writing = false;
                self->doWrite();
            }));
}

void Connection::doClose() {
    if (m_closed.exchange(true)) {
        return;
    }

    std::error_code ignored;
    m_socket.shutdown(asio::ip::tcp::socket::shutdown_both, ignored);
    m_socket.close(ignored);
    // 有在途写时不能清队列：async_write 的缓冲区指向 front()，
    // 提前销毁会让完成回调踩到已释放内存（0xC0000374）。交给写回调收尾。
    if (!m_writing) {
        m_writeQueue.clear();
    }
    // m_payload 可能是挂起读的缓冲区，同样不能在关闭时释放，留给对象析构。

    spdlog::info("signal connection closed: id={} peer={} queue={} writing={}",
                 m_id, m_remoteEndpoint, m_writeQueue.size(), m_writing ? 1 : 0);

    if (!m_reportedClose) {
        m_reportedClose = true;
        auto onClose = std::move(m_onClose);
        if (onClose) {
            auto self = shared_from_this();
            onClose(std::move(self));
        }
    }
}

}  // namespace ra::server
