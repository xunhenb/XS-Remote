#include "ra/client/NetworkClient.h"

#include <exception>
#include <utility>

#include <asio/bind_executor.hpp>
#include <asio/buffer.hpp>
#include <asio/connect.hpp>
#include <asio/error.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/post.hpp>
#include <asio/read.hpp>
#include <asio/write.hpp>
#include <spdlog/spdlog.h>

namespace ra::client {
namespace {

constexpr std::size_t kHeaderSize = common::kSignalHeaderSize;
constexpr std::uint32_t kMaxPayload = common::kMaxSignalPayloadBytes;

}  // namespace

NetworkClient::NetworkClient()
    : m_workGuard(asio::make_work_guard(m_io)),
      m_socket(m_io),
      m_resolver(m_io) {
    m_thread = std::thread([this]() { run(); });
}

NetworkClient::~NetworkClient() {
    stop();
}

void NetworkClient::setEventHandler(EventHandler handler) {
    const std::scoped_lock lock(m_handlerMutex);
    m_eventHandler = std::move(handler);
}

void NetworkClient::connectTo(std::string host, std::uint16_t port) {
    if (m_stopping.load(std::memory_order_relaxed)) {
        return;
    }
    if (m_connected.load(std::memory_order_relaxed) ||
        m_connecting.exchange(true)) {
        return;
    }
    asio::post(m_io, [this, host = std::move(host), port]() mutable {
        doResolve(std::move(host), port);
    });
}

void NetworkClient::doResolve(std::string host, std::uint16_t port) {
    if (m_stopping.load(std::memory_order_relaxed)) {
        return;
    }
    m_resolver.async_resolve(
        host, std::to_string(port),
        [this](const std::error_code& error, asio::ip::tcp::resolver::results_type results) {
            if (error) {
                m_connecting.store(false);
                emit(NetworkEvent{NetworkEvent::Kind::Error, common::SignalType::Error,
                                  {}, "resolve failed: " + error.message()});
                return;
            }
            asio::async_connect(
                m_socket, results,
                [this](const std::error_code& connectError,
                       const asio::ip::tcp::endpoint&) {
                    if (connectError) {
                        m_connecting.store(false);
                        emit(NetworkEvent{NetworkEvent::Kind::Error,
                                          common::SignalType::Error, {},
                                          "connect failed: " + connectError.message()});
                        return;
                    }
                    std::error_code optionError;
                    m_socket.set_option(asio::ip::tcp::no_delay(true), optionError);
                    m_socket.set_option(asio::socket_base::keep_alive(true), optionError);
                    m_connected.store(true);
                    m_connecting.store(false);
                    emit(NetworkEvent{NetworkEvent::Kind::Connected,
                                      common::SignalType::Hello, {}, {}});
                    doReadHeader();
                });
        });
}

void NetworkClient::disconnect() {
    postClose("client disconnect", true);
}

void NetworkClient::stop() {
    if (m_stopping.exchange(true)) {
        return;
    }
    asio::post(m_io, [this]() {
        closeSocket("client shutdown", false);
        m_workGuard.reset();
    });
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void NetworkClient::send(common::SignalType type, const nlohmann::json& payload) {
    if (!m_connected.load(std::memory_order_relaxed)) {
        return;
    }
    const std::string body = payload.dump();
    auto bytes = common::encodeSignalFrame(type, body);
    if (bytes.empty()) {
        return;
    }
    auto sharedBytes = std::make_shared<std::vector<std::byte>>(std::move(bytes));
    asio::post(m_io, [this, sharedBytes]() {
        if (!m_connected.load(std::memory_order_relaxed)) {
            return;
        }
        m_writeQueue.push_back(sharedBytes);
        if (!m_writing) {
            doWrite();
        }
    });
}

void NetworkClient::run() {
    try {
        m_io.run();
    } catch (const std::exception& ex) {
        spdlog::error("network thread exception: {}", ex.what());
        emit(NetworkEvent{NetworkEvent::Kind::Error, common::SignalType::Error,
                          {}, ex.what()});
    }
}

void NetworkClient::doReadHeader() {
    if (!m_connected.load(std::memory_order_relaxed)) {
        return;
    }
    m_readBuffer.assign(kHeaderSize, std::byte{0});
    asio::async_read(
        m_socket, asio::buffer(m_readBuffer.data(), m_readBuffer.size()),
        [this](const std::error_code& error, std::size_t transferred) {
            if (error) {
                closeSocket("read header: " + error.message(), true);
                return;
            }
            if (transferred != kHeaderSize) {
                closeSocket("short signal header", true);
                return;
            }
            auto decoded = common::decodeSignalHeader(
                std::span<const std::byte, common::kSignalHeaderSize>(m_readBuffer));
            if (!decoded) {
                closeSocket(decoded.error(), true);
                return;
            }
            m_pendingHeader = decoded.value();
            if (m_pendingHeader.payloadLength == 0) {
                emit(NetworkEvent{NetworkEvent::Kind::Message, m_pendingHeader.type,
                                  nlohmann::json::object(), {}});
                doReadHeader();
                return;
            }
            m_readBuffer.assign(m_pendingHeader.payloadLength, std::byte{0});
            doReadPayload();
        });
}

void NetworkClient::doReadPayload() {
    asio::async_read(
        m_socket, asio::buffer(m_readBuffer.data(), m_readBuffer.size()),
        [this](const std::error_code& error, std::size_t transferred) {
            if (error) {
                closeSocket("read payload: " + error.message(), true);
                return;
            }
            if (transferred != m_pendingHeader.payloadLength) {
                closeSocket("short signal payload", true);
                return;
            }
            nlohmann::json payload = nlohmann::json::object();
            if (!m_readBuffer.empty()) {
                const std::string text(
                    reinterpret_cast<const char*>(m_readBuffer.data()),
                    m_readBuffer.size());
                payload = nlohmann::json::parse(text, nullptr, false);
                if (payload.is_discarded()) {
                    payload = nlohmann::json{{"raw", text}};
                }
            }
            emit(NetworkEvent{NetworkEvent::Kind::Message, m_pendingHeader.type,
                              std::move(payload), {}});
            doReadHeader();
        });
}

void NetworkClient::doWrite() {
    if (m_writeQueue.empty() || !m_connected.load(std::memory_order_relaxed)) {
        m_writing = false;
        return;
    }
    m_writing = true;
    auto bytes = m_writeQueue.front();
    asio::async_write(
        m_socket, asio::buffer(bytes->data(), bytes->size()),
        [this, bytes](const std::error_code& error, std::size_t) {
            if (error) {
                closeSocket("write: " + error.message(), true);
                return;
            }
            m_writeQueue.pop_front();
            m_writing = false;
            doWrite();
        });
}

void NetworkClient::closeSocket(std::string reason, bool emitEvent) {
    if (!m_connected.exchange(false) && !emitEvent) {
        return;
    }
    m_connecting.store(false);
    std::error_code ignored;
    m_socket.shutdown(asio::ip::tcp::socket::shutdown_both, ignored);
    m_socket.close(ignored);
    m_resolver.cancel();
    m_writeQueue.clear();
    m_writing = false;
    if (emitEvent && !m_stopping.load(std::memory_order_relaxed)) {
        emit(NetworkEvent{NetworkEvent::Kind::Disconnected,
                          common::SignalType::Error, {}, std::move(reason)});
    }
}

void NetworkClient::postClose(std::string reason, bool emitEvent) {
    asio::post(m_io, [this, reason = std::move(reason), emitEvent]() {
        closeSocket(reason, emitEvent);
    });
}

void NetworkClient::emit(NetworkEvent event) {
    EventHandler handler;
    {
        const std::scoped_lock lock(m_handlerMutex);
        handler = m_eventHandler;
    }
    if (handler) {
        handler(std::move(event));
    }
}

}  // namespace ra::client
