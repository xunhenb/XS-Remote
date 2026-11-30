#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include "ra/common/Result.h"

namespace ra::common {

struct TlsClientOptions {
    std::string serverHost;
    std::uint16_t serverPort = 8443;
    std::string serverName;
    std::string caFile;
    bool insecure = false;
};

// 在 127.0.0.1 上开一个本地明文监听，把连接转成 TLS 后转发到公网服务端。
// 这样现有阻塞/asio 明文信令代码不需要改协议。
class TlsClientProxy {
public:
    explicit TlsClientProxy(TlsClientOptions options);
    ~TlsClientProxy();

    TlsClientProxy(const TlsClientProxy&) = delete;
    TlsClientProxy& operator=(const TlsClientProxy&) = delete;

    [[nodiscard]] Result<void> start();
    [[nodiscard]] std::uint16_t localPort() const noexcept { return m_localPort; }

private:
    void acceptLoop();
    void handleClient(void* clientSocket);

    TlsClientOptions m_options;
    std::uint64_t m_listener = static_cast<std::uint64_t>(~0ull);
    std::uint16_t m_localPort = 0;
    void* m_context = nullptr;
    std::thread m_thread;
    std::atomic_bool m_stopping{false};
};

// 公网 TLS 入口，解密后转发到 127.0.0.1 的明文信令服务。
class TlsServerProxy {
public:
    TlsServerProxy(std::string listenAddress, std::uint16_t publicPort,
                   std::string internalHost, std::uint16_t internalPort,
                   std::string certFile, std::string keyFile);
    ~TlsServerProxy();

    TlsServerProxy(const TlsServerProxy&) = delete;
    TlsServerProxy& operator=(const TlsServerProxy&) = delete;

    [[nodiscard]] Result<void> start();

private:
    void acceptLoop();
    void handleClient(void* clientSocket);

    std::string m_listenAddress;
    std::uint16_t m_publicPort = 0;
    std::string m_internalHost;
    std::uint16_t m_internalPort = 0;
    std::string m_certFile;
    std::string m_keyFile;
    std::uint64_t m_listener = static_cast<std::uint64_t>(~0ull);
    void* m_context = nullptr;
    std::thread m_thread;
    std::atomic_bool m_stopping{false};
};

}  // namespace ra::common
