#include "ra/server/RelayServer.h"

#include <utility>
#include <vector>

#include <asio/buffer.hpp>
#include <asio/error.hpp>
#include <asio/ip/address.hpp>
#include <asio/ip/udp.hpp>
#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

namespace ra::server {
namespace {

std::uint32_t readToken(const std::uint8_t* data) noexcept {
    return (static_cast<std::uint32_t>(data[0]) << 24) |
           (static_cast<std::uint32_t>(data[1]) << 16) |
           (static_cast<std::uint32_t>(data[2]) << 8) |
           data[3];
}

bool sameEndpoint(
    const asio::ip::udp::endpoint& left,
    const asio::ip::udp::endpoint& right) noexcept {
    return left.port() == right.port() && left.address() == right.address();
}

}  // namespace

RelayServer::RelayServer(asio::io_context& io)
    : m_io(io), m_socket(io) {}

RelayServer::~RelayServer() {
    stop();
}

common::Result<void> RelayServer::start(std::uint16_t port) {
    std::error_code error;
    m_socket.open(asio::ip::udp::v4(), error);
    if (error) {
        return common::Result<void>::failure(
            fmt::format("relay socket open failed: {}", error.message()));
    }
    m_socket.set_option(asio::socket_base::reuse_address(true), error);
    if (error) {
        m_socket.close();
        return common::Result<void>::failure(
            fmt::format("relay SO_REUSEADDR failed: {}", error.message()));
    }
    m_socket.bind(
        asio::ip::udp::endpoint(asio::ip::make_address("0.0.0.0"), port), error);
    if (error) {
        m_socket.close();
        return common::Result<void>::failure(fmt::format(
            "relay bind 0.0.0.0:{} failed: {}", port, error.message()));
    }
    m_port = m_socket.local_endpoint(error).port();
    if (error) {
        m_port = port;
    }
    spdlog::info("UDP relay listening on 0.0.0.0:{}", m_port);
    doReceive();
    return common::Result<void>{};
}

void RelayServer::stop() {
    std::error_code ignored;
    m_socket.close(ignored);
}

void RelayServer::addToken(std::uint32_t token) {
    const std::scoped_lock lock(m_mutex);
    m_pairs[token] = RelayPair{};
}

void RelayServer::removeToken(std::uint32_t token) {
    const std::scoped_lock lock(m_mutex);
    m_pairs.erase(token);
}

void RelayServer::doReceive() {
    m_socket.async_receive_from(
        asio::buffer(m_receiveBuffer), m_remotePlaceholder,
        [this](const std::error_code& error, std::size_t bytes) {
            handleReceive(error, bytes, m_remotePlaceholder);
            if (error != asio::error::operation_aborted) {
                doReceive();
            }
        });
}

void RelayServer::handleReceive(
    const std::error_code& error, std::size_t bytes,
    asio::ip::udp::endpoint sender) {
    if (error) {
        if (error != asio::error::operation_aborted) {
            spdlog::warn("relay receive failed: {}", error.message());
        }
        return;
    }
    if (bytes <= 4) {
        return;
    }

    const std::uint32_t token = readToken(m_receiveBuffer.data());
    auto payload = std::make_shared<std::vector<std::uint8_t>>(
        m_receiveBuffer.begin(), m_receiveBuffer.begin() + bytes);

    std::optional<asio::ip::udp::endpoint> target;
    {
        const std::scoped_lock lock(m_mutex);
        const auto iterator = m_pairs.find(token);
        if (iterator == m_pairs.end()) {
            return;
        }
        auto& pair = iterator->second;
        if (!pair.first.has_value()) {
            pair.first = sender;
            spdlog::info("relay token {} learned endpoint A {}:{}", token,
                         sender.address().to_string(), sender.port());
            return;
        }
        if (sameEndpoint(pair.first.value(), sender)) {
            target = pair.second;
        } else if (!pair.second.has_value()) {
            pair.second = sender;
            target = pair.first;
            spdlog::info("relay token {} learned endpoint B {}:{}", token,
                         sender.address().to_string(), sender.port());
        } else if (sameEndpoint(pair.second.value(), sender)) {
            target = pair.first;
        }
    }

    if (!target.has_value()) {
        return;
    }
    spdlog::debug("relay token {} forward {} bytes {}:{} -> {}:{}", token, bytes,
                  sender.address().to_string(), sender.port(),
                  target->address().to_string(), target->port());

    m_socket.async_send_to(
        asio::buffer(*payload), target.value(),
        [payload](const std::error_code& sendError, std::size_t) {
            if (sendError && sendError != asio::error::operation_aborted) {
                spdlog::debug("relay forward failed: {}", sendError.message());
            }
        });
}

}  // namespace ra::server
