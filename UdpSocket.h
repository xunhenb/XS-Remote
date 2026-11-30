#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <winsock2.h>

#include "ra/common/Result.h"

namespace ra::common {

struct UdpEndpoint {
    std::string ip;
    std::uint16_t port = 0;

    [[nodiscard]] bool valid() const noexcept { return !ip.empty() && port != 0; }
    [[nodiscard]] bool operator==(const UdpEndpoint& other) const noexcept {
        return port == other.port && ip == other.ip;
    }
};

// 阻塞式 UDP socket：媒体线程/KCP 线程各自使用独立接收循环，发送加锁。
class UdpSocket {
public:
    UdpSocket();
    ~UdpSocket();

    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    [[nodiscard]] Result<void> open(std::uint16_t preferredPort = 0);
    [[nodiscard]] Result<std::uint16_t> openInRange(
        std::uint16_t first, std::uint16_t last);
    void close() noexcept;

    [[nodiscard]] bool isOpen() const noexcept { return m_socket != INVALID_SOCKET; }
    [[nodiscard]] std::uint16_t localPort() const noexcept { return m_localPort; }

    [[nodiscard]] Result<void> sendTo(
        const UdpEndpoint& endpoint, std::span<const std::uint8_t> bytes);
    [[nodiscard]] Result<std::vector<std::uint8_t>> receive(
        UdpEndpoint& sender, int timeoutMilliseconds);

    [[nodiscard]] static std::string localIpv4();

private:
    SOCKET m_socket = INVALID_SOCKET;
    std::uint16_t m_localPort = 0;
    std::mutex m_sendMutex;
};

}  // namespace ra::common
