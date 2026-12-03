#include "ra/common/UdpSocket.h"

#include <algorithm>
#include <cstring>

#include <ws2tcpip.h>
#include <spdlog/fmt/fmt.h>

#pragma comment(lib, "ws2_32.lib")

namespace ra::common {
namespace {

class WinsockScope {
public:
    WinsockScope() {
        WSADATA data{};
        m_ok = ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    ~WinsockScope() {
        if (m_ok) {
            ::WSACleanup();
        }
    }
    [[nodiscard]] bool ok() const noexcept { return m_ok; }

private:
    bool m_ok = false;
};

WinsockScope& winsock() {
    static WinsockScope scope;
    return scope;
}

}  // namespace

UdpSocket::UdpSocket() {
    winsock();
}

UdpSocket::~UdpSocket() {
    close();
}

Result<void> UdpSocket::open(std::uint16_t preferredPort) {
    close();
    m_socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (m_socket == INVALID_SOCKET) {
        return Result<void>::failure(fmt::format("socket() failed: {}", ::WSAGetLastError()));
    }

    int receiveBuffer = 4 * 1024 * 1024;
    ::setsockopt(m_socket, SOL_SOCKET, SO_RCVBUF,
                 reinterpret_cast<const char*>(&receiveBuffer),
                 sizeof(receiveBuffer));
    int sendBuffer = 1024 * 1024;
    ::setsockopt(m_socket, SOL_SOCKET, SO_SNDBUF,
                 reinterpret_cast<const char*>(&sendBuffer), sizeof(sendBuffer));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(preferredPort);
    if (::bind(m_socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
        const int error = ::WSAGetLastError();
        close();
        return Result<void>::failure(
            fmt::format("bind UDP port {} failed: {}", preferredPort, error));
    }

    int length = sizeof(address);
    if (::getsockname(m_socket, reinterpret_cast<sockaddr*>(&address), &length) == 0) {
        m_localPort = ntohs(address.sin_port);
    }
    return Result<void>{};
}

Result<std::uint16_t> UdpSocket::openInRange(
    std::uint16_t first, std::uint16_t last) {
    if (first == 0 || last < first) {
        const auto opened = open(0);
        if (!opened) {
            return Result<std::uint16_t>::failure(opened.error());
        }
        return m_localPort;
    }
    for (unsigned port = first; port <= last; ++port) {
        const auto opened = open(static_cast<std::uint16_t>(port));
        if (opened) {
            return m_localPort;
        }
    }
    const auto fallback = open(0);
    if (!fallback) {
        return Result<std::uint16_t>::failure(fallback.error());
    }
    return m_localPort;
}

void UdpSocket::close() noexcept {
    if (m_socket != INVALID_SOCKET) {
        ::closesocket(m_socket);
        m_socket = INVALID_SOCKET;
    }
    m_localPort = 0;
}

Result<void> UdpSocket::sendTo(
    const UdpEndpoint& endpoint, std::span<const std::uint8_t> bytes) {
    if (!isOpen()) {
        return Result<void>::failure("UDP socket is not open");
    }
    if (endpoint.ip.empty() || endpoint.port == 0) {
        return Result<void>::failure("invalid UDP endpoint");
    }

    int receiveBuffer = 4 * 1024 * 1024;
    ::setsockopt(m_socket, SOL_SOCKET, SO_RCVBUF,
                 reinterpret_cast<const char*>(&receiveBuffer),
                 sizeof(receiveBuffer));
    int sendBuffer = 1024 * 1024;
    ::setsockopt(m_socket, SOL_SOCKET, SO_SNDBUF,
                 reinterpret_cast<const char*>(&sendBuffer), sizeof(sendBuffer));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(endpoint.port);
    if (::inet_pton(AF_INET, endpoint.ip.c_str(), &address.sin_addr) != 1) {
        return Result<void>::failure("invalid UDP IPv4 address: " + endpoint.ip);
    }

    const std::scoped_lock lock(m_sendMutex);
    const int sent = ::sendto(
        m_socket, reinterpret_cast<const char*>(bytes.data()),
        static_cast<int>(bytes.size()), 0,
        reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    if (sent == SOCKET_ERROR) {
        return Result<void>::failure(
            fmt::format("sendto failed: {}", ::WSAGetLastError()));
    }
    return Result<void>{};
}

Result<std::vector<std::uint8_t>> UdpSocket::receive(
    UdpEndpoint& sender, int timeoutMilliseconds) {
    if (!isOpen()) {
        return Result<std::vector<std::uint8_t>>::failure("UDP socket is not open");
    }

    fd_set readSet{};
    FD_ZERO(&readSet);
    FD_SET(m_socket, &readSet);
    timeval timeout{};
    timeout.tv_sec = timeoutMilliseconds / 1000;
    timeout.tv_usec = (timeoutMilliseconds % 1000) * 1000;
    const int selected = ::select(0, &readSet, nullptr, nullptr, &timeout);
    if (selected == 0) {
        return Result<std::vector<std::uint8_t>>::failure("timeout");
    }
    if (selected == SOCKET_ERROR) {
        return Result<std::vector<std::uint8_t>>::failure(
            fmt::format("select failed: {}", ::WSAGetLastError()));
    }

    std::vector<std::uint8_t> buffer(2048);
    sockaddr_in from{};
    int fromLength = sizeof(from);
    const int received = ::recvfrom(
        m_socket, reinterpret_cast<char*>(buffer.data()),
        static_cast<int>(buffer.size()), 0,
        reinterpret_cast<sockaddr*>(&from), &fromLength);
    if (received == SOCKET_ERROR) {
        return Result<std::vector<std::uint8_t>>::failure(
            fmt::format("recvfrom failed: {}", ::WSAGetLastError()));
    }
    buffer.resize(static_cast<std::size_t>(received));

    char text[INET_ADDRSTRLEN]{};
    ::inet_ntop(AF_INET, &from.sin_addr, text, sizeof(text));
    sender.ip = text;
    sender.port = ntohs(from.sin_port);
    return buffer;
}

std::string UdpSocket::localIpv4() {
    char hostName[256]{};
    if (::gethostname(hostName, sizeof(hostName)) != 0) {
        return "127.0.0.1";
    }
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* results = nullptr;
    if (::getaddrinfo(hostName, nullptr, &hints, &results) != 0) {
        return "127.0.0.1";
    }

    std::string fallback = "127.0.0.1";
    for (auto* entry = results; entry != nullptr; entry = entry->ai_next) {
        const auto* address = reinterpret_cast<const sockaddr_in*>(entry->ai_addr);
        char text[INET_ADDRSTRLEN]{};
        if (::inet_ntop(AF_INET, &address->sin_addr, text, sizeof(text)) != nullptr) {
            const std::string ip = text;
            if (ip.rfind("127.", 0) != 0) {
                fallback = ip;
                break;
            }
        }
    }
    ::freeaddrinfo(results);
    return fallback;
}

}  // namespace ra::common
