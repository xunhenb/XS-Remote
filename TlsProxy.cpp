#include "ra/common/TlsProxy.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <Windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

namespace ra::common {
namespace {

constexpr int kFileTypePem = 1;
constexpr int kVerifyNone = 0;
constexpr int kVerifyPeer = 1;
constexpr int kTls12 = 0x0303;
constexpr int kErrorWantRead = 2;
constexpr int kErrorWantWrite = 3;
constexpr int kErrorZeroReturn = 6;
constexpr int kSslCtrlSetSni = 55;
constexpr int kNameTypeHost = 0;

struct OpenSslApi {
    HMODULE ssl = nullptr;
    HMODULE crypto = nullptr;

    void* (*TLS_client_method)() = nullptr;
    void* (*TLS_server_method)() = nullptr;
    void* (*SSL_CTX_new)(void*) = nullptr;
    void (*SSL_CTX_free)(void*) = nullptr;
    int (*SSL_CTX_use_certificate_file)(void*, const char*, int) = nullptr;
    int (*SSL_CTX_use_PrivateKey_file)(void*, const char*, int) = nullptr;
    int (*SSL_CTX_check_private_key)(void*) = nullptr;
    int (*SSL_CTX_load_verify_locations)(void*, const char*, const char*) = nullptr;
    int (*SSL_CTX_set_default_verify_paths)(void*) = nullptr;
    void (*SSL_CTX_set_verify)(void*, int, void*) = nullptr;
    long (*SSL_CTX_ctrl)(void*, int, long, void*) = nullptr;
    int (*SSL_CTX_set_cipher_list)(void*, const char*) = nullptr;
    void* (*SSL_new)(void*) = nullptr;
    void (*SSL_free)(void*) = nullptr;
    int (*SSL_set_fd)(void*, int) = nullptr;
    int (*SSL_pending)(void*) = nullptr;
    int (*SSL_connect)(void*) = nullptr;
    int (*SSL_accept)(void*) = nullptr;
    int (*SSL_read)(void*, void*, int) = nullptr;
    int (*SSL_write)(void*, const void*, int) = nullptr;
    int (*SSL_shutdown)(void*) = nullptr;
    int (*SSL_get_error)(void*, int) = nullptr;
    long (*SSL_ctrl)(void*, int, long, void*) = nullptr;
    int (*SSL_set1_host)(void*, const char*) = nullptr;
    long (*SSL_get_verify_result)(void*) = nullptr;
    unsigned long (*ERR_get_error)() = nullptr;
    void (*ERR_error_string_n)(unsigned long, char*, std::size_t) = nullptr;
    const char* (*X509_verify_cert_error_string)(long) = nullptr;
    int (*OPENSSL_init_ssl)(std::uint64_t, const void*) = nullptr;

    [[nodiscard]] bool load(std::string& error) {
        if (ssl != nullptr) {
            return true;
        }
        wchar_t modulePath[MAX_PATH]{};
        const DWORD length = ::GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
        const std::filesystem::path directory =
            length > 0 ? std::filesystem::path(modulePath).parent_path()
                       : std::filesystem::path{};
        const auto loadOne = [&](const wchar_t* name) -> HMODULE {
            const auto local = directory / name;
            HMODULE module = ::LoadLibraryW(local.c_str());
            if (module == nullptr) {
                module = ::LoadLibraryW(name);
            }
            return module;
        };
        crypto = loadOne(L"libcrypto-3-x64.dll");
        ssl = loadOne(L"libssl-3-x64.dll");
        if (crypto == nullptr || ssl == nullptr) {
            error = "无法加载 OpenSSL 3 DLL（libssl-3-x64.dll/libcrypto-3-x64.dll）";
            return false;
        }
        const auto loadSymbol = [&](HMODULE module, const char* name) -> void* {
            return reinterpret_cast<void*>(::GetProcAddress(module, name));
        };
#define RA_LOAD_SSL(field, name)                                                     \
    field = reinterpret_cast<decltype(field)>(loadSymbol(ssl, name));                \
    if (field == nullptr) {                                                          \
        error = std::string("OpenSSL 缺少符号: ") + name;                            \
        return false;                                                                \
    }
#define RA_LOAD_CRYPTO(field, name)                                                  \
    field = reinterpret_cast<decltype(field)>(loadSymbol(crypto, name));             \
    if (field == nullptr) {                                                          \
        error = std::string("OpenSSL 缺少符号: ") + name;                            \
        return false;                                                                \
    }
        RA_LOAD_SSL(TLS_client_method, "TLS_client_method");
        RA_LOAD_SSL(TLS_server_method, "TLS_server_method");
        RA_LOAD_SSL(SSL_CTX_new, "SSL_CTX_new");
        RA_LOAD_SSL(SSL_CTX_free, "SSL_CTX_free");
        RA_LOAD_SSL(SSL_CTX_use_certificate_file, "SSL_CTX_use_certificate_file");
        RA_LOAD_SSL(SSL_CTX_use_PrivateKey_file, "SSL_CTX_use_PrivateKey_file");
        RA_LOAD_SSL(SSL_CTX_check_private_key, "SSL_CTX_check_private_key");
        RA_LOAD_SSL(SSL_CTX_load_verify_locations, "SSL_CTX_load_verify_locations");
        RA_LOAD_SSL(SSL_CTX_set_default_verify_paths, "SSL_CTX_set_default_verify_paths");
        RA_LOAD_SSL(SSL_CTX_set_verify, "SSL_CTX_set_verify");
        RA_LOAD_SSL(SSL_CTX_ctrl, "SSL_CTX_ctrl");
        RA_LOAD_SSL(SSL_CTX_set_cipher_list, "SSL_CTX_set_cipher_list");
        RA_LOAD_SSL(SSL_new, "SSL_new");
        RA_LOAD_SSL(SSL_free, "SSL_free");
        RA_LOAD_SSL(SSL_set_fd, "SSL_set_fd");
        RA_LOAD_SSL(SSL_pending, "SSL_pending");
        RA_LOAD_SSL(SSL_connect, "SSL_connect");
        RA_LOAD_SSL(SSL_accept, "SSL_accept");
        RA_LOAD_SSL(SSL_read, "SSL_read");
        RA_LOAD_SSL(SSL_write, "SSL_write");
        RA_LOAD_SSL(SSL_shutdown, "SSL_shutdown");
        RA_LOAD_SSL(SSL_get_error, "SSL_get_error");
        RA_LOAD_SSL(SSL_ctrl, "SSL_ctrl");
        RA_LOAD_SSL(SSL_set1_host, "SSL_set1_host");
        RA_LOAD_SSL(SSL_get_verify_result, "SSL_get_verify_result");
        RA_LOAD_SSL(OPENSSL_init_ssl, "OPENSSL_init_ssl");
        RA_LOAD_CRYPTO(ERR_get_error, "ERR_get_error");
        RA_LOAD_CRYPTO(ERR_error_string_n, "ERR_error_string_n");
        RA_LOAD_CRYPTO(X509_verify_cert_error_string, "X509_verify_cert_error_string");
#undef RA_LOAD_SSL
#undef RA_LOAD_CRYPTO
        if (OPENSSL_init_ssl != nullptr) {
            OPENSSL_init_ssl(0, nullptr);
        }
        return true;
    }
};

OpenSslApi g_api;
std::once_flag g_apiOnce;
std::string g_apiError;

bool ensureOpenSsl(std::string& error) {
    std::call_once(g_apiOnce, []() { (void)g_api.load(g_apiError); });
    if (g_api.ssl == nullptr) {
        error = g_apiError;
        return false;
    }
    return true;
}

std::string sslErrorText(const char* operation) {
    const unsigned long code = g_api.ERR_get_error != nullptr ? g_api.ERR_get_error() : 0;
    char buffer[256]{};
    if (code != 0 && g_api.ERR_error_string_n != nullptr) {
        g_api.ERR_error_string_n(code, buffer, sizeof(buffer));
    }
    return fmt::format("{}失败: {}", operation,
                       buffer[0] != '\0' ? buffer : "未知 TLS 错误");
}

void setSocketTimeout(std::uint64_t socketValue, int seconds) {
    const SOCKET socket = static_cast<SOCKET>(socketValue);
    DWORD timeout = static_cast<DWORD>(seconds * 1000);
    ::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO,
                 reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    ::setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO,
                 reinterpret_cast<const char*>(&timeout), sizeof(timeout));
}

void closeSocket(std::uint64_t& socketValue) {
    if (socketValue != static_cast<std::uint64_t>(~0ull)) {
        ::closesocket(static_cast<SOCKET>(socketValue));
        socketValue = static_cast<std::uint64_t>(~0ull);
    }
}

bool sendAll(std::uint64_t socketValue, const char* data, std::size_t size) {
    std::size_t sent = 0;
    while (sent < size) {
        const int result = ::send(static_cast<SOCKET>(socketValue), data + sent,
                                  static_cast<int>(size - sent), 0);
        if (result <= 0) {
            return false;
        }
        sent += static_cast<std::size_t>(result);
    }
    return true;
}

std::uint64_t connectTcp(const std::string& host, std::uint16_t port,
                         std::string& error) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* result = nullptr;
    const std::string portText = std::to_string(port);
    if (::getaddrinfo(host.c_str(), portText.c_str(), &hints, &result) != 0) {
        error = "无法解析服务器地址: " + host;
        return static_cast<std::uint64_t>(~0ull);
    }
    std::uint64_t socketValue = static_cast<std::uint64_t>(~0ull);
    for (addrinfo* entry = result; entry != nullptr; entry = entry->ai_next) {
        const SOCKET socket = ::socket(entry->ai_family, entry->ai_socktype,
                                       entry->ai_protocol);
        if (socket == INVALID_SOCKET) {
            continue;
        }
        if (::connect(socket, entry->ai_addr,
                      static_cast<int>(entry->ai_addrlen)) == 0) {
            socketValue = static_cast<std::uint64_t>(socket);
            break;
        }
        ::closesocket(socket);
    }
    ::freeaddrinfo(result);
    if (socketValue == static_cast<std::uint64_t>(~0ull)) {
        error = fmt::format("无法连接到 {}:{}", host, port);
    }
    return socketValue;
}

bool sslHandshake(void* ssl, bool server, std::string& error) {
    for (;;) {
        const int result = server ? g_api.SSL_accept(ssl) : g_api.SSL_connect(ssl);
        if (result == 1) {
            return true;
        }
        const int code = g_api.SSL_get_error(ssl, result);
        if (code == kErrorWantRead || code == kErrorWantWrite) {
            continue;
        }
        error = sslErrorText(server ? "TLS 服务端握手" : "TLS 客户端握手");
        return false;
    }
}

void setNonBlocking(std::uint64_t socketValue) {
    u_long mode = 1;
    ::ioctlsocket(static_cast<SOCKET>(socketValue), FIONBIO, &mode);
}

bool wouldBlock() {
    const int error = ::WSAGetLastError();
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
}

bool sendAllNonBlocking(std::uint64_t socketValue, const char* data,
                        std::size_t size) {
    std::size_t sent = 0;
    while (sent < size) {
        const int result = ::send(static_cast<SOCKET>(socketValue), data + sent,
                                  static_cast<int>(size - sent), 0);
        if (result > 0) {
            sent += static_cast<std::size_t>(result);
            continue;
        }
        if (result < 0 && wouldBlock()) {
            fd_set writeSet{};
            FD_ZERO(&writeSet);
            FD_SET(static_cast<SOCKET>(socketValue), &writeSet);
            timeval timeout{0, 200000};
            if (::select(0, nullptr, &writeSet, nullptr, &timeout) <= 0) {
                continue;
            }
            continue;
        }
        return false;
    }
    return true;
}

void pumpTunnel(std::uint64_t tlsSocket, void* ssl,
                std::uint64_t plainSocket) {
    // 单线程 select 泵：同一 SSL 对象只允许串行 SSL_read/SSL_write，
    // 避免双线程同时操作 OpenSSL 造成登录响应偶发丢失。
    setNonBlocking(tlsSocket);
    setNonBlocking(plainSocket);
    bool finished = false;

    while (!finished) {
        fd_set readSet{};
        FD_ZERO(&readSet);
        FD_SET(static_cast<SOCKET>(tlsSocket), &readSet);
        FD_SET(static_cast<SOCKET>(plainSocket), &readSet);
        timeval timeout{0, 200000};
        const int selected =
            ::select(0, &readSet, nullptr, nullptr, &timeout);
        if (selected < 0) {
            break;
        }

        if (selected == 0) {
            continue;
        }

        if (FD_ISSET(static_cast<SOCKET>(plainSocket), &readSet)) {
            std::array<char, 32 * 1024> buffer{};
            const int read = ::recv(static_cast<SOCKET>(plainSocket), buffer.data(),
                                    static_cast<int>(buffer.size()), 0);
            if (read <= 0) {
                if (read < 0 && wouldBlock()) {
                    continue;
                }
                finished = true;
                break;
            }
            int offset = 0;
            while (offset < read) {
                const int written = g_api.SSL_write(ssl, buffer.data() + offset,
                                                    read - offset);
                if (written > 0) {
                    offset += written;
                    continue;
                }
                const int code = g_api.SSL_get_error(ssl, written);
                if (code == kErrorWantRead || code == kErrorWantWrite) {
                    fd_set waitSet{};
                    FD_ZERO(&waitSet);
                    if (code == kErrorWantWrite) {
                        FD_SET(static_cast<SOCKET>(tlsSocket), &waitSet);
                        timeval wait{0, 200000};
                        ::select(0, nullptr, &waitSet, nullptr, &wait);
                    } else {
                        FD_SET(static_cast<SOCKET>(tlsSocket), &waitSet);
                        timeval wait{0, 200000};
                        ::select(0, &waitSet, nullptr, nullptr, &wait);
                    }
                    continue;
                }
                finished = true;
                break;
            }
        }

        if (!finished &&
            (FD_ISSET(static_cast<SOCKET>(tlsSocket), &readSet) ||
             (g_api.SSL_pending != nullptr && g_api.SSL_pending(ssl) > 0))) {
            for (;;) {
                std::array<char, 32 * 1024> buffer{};
                const int read = g_api.SSL_read(ssl, buffer.data(),
                                                static_cast<int>(buffer.size()));
                if (read > 0) {
                    if (!sendAllNonBlocking(plainSocket, buffer.data(),
                                            static_cast<std::size_t>(read))) {
                        finished = true;
                        break;
                    }
                    if (g_api.SSL_pending == nullptr || g_api.SSL_pending(ssl) <= 0) {
                        break;
                    }
                    continue;
                }
                const int code = g_api.SSL_get_error(ssl, read);
                if (code == kErrorWantRead || code == kErrorWantWrite) {
                    break;
                }
                finished = true;
                break;
            }
        }
    }

    ::shutdown(static_cast<SOCKET>(tlsSocket), SD_BOTH);
    ::shutdown(static_cast<SOCKET>(plainSocket), SD_BOTH);
}

std::uint16_t bindListener(const std::string& address, std::uint16_t port,
                           std::uint64_t& listener, std::string& error) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE;
    addrinfo* result = nullptr;
    const std::string portText = std::to_string(port);
    if (::getaddrinfo(address.empty() ? nullptr : address.c_str(), portText.c_str(),
                      &hints, &result) != 0) {
        error = "无法解析监听地址: " + address;
        return 0;
    }
    SOCKET socket = INVALID_SOCKET;
    for (addrinfo* entry = result; entry != nullptr; entry = entry->ai_next) {
        socket = ::socket(entry->ai_family, entry->ai_socktype, entry->ai_protocol);
        if (socket == INVALID_SOCKET) {
            continue;
        }
        BOOL reuse = TRUE;
        ::setsockopt(socket, SOL_SOCKET, SO_REUSEADDR,
                     reinterpret_cast<const char*>(&reuse), sizeof(reuse));
        if (::bind(socket, entry->ai_addr, static_cast<int>(entry->ai_addrlen)) == 0 &&
            ::listen(socket, SOMAXCONN) == 0) {
            break;
        }
        ::closesocket(socket);
        socket = INVALID_SOCKET;
    }
    ::freeaddrinfo(result);
    if (socket == INVALID_SOCKET) {
        error = fmt::format("无法监听 {}:{}", address, port);
        return 0;
    }
    sockaddr_in local{};
    int length = sizeof(local);
    ::getsockname(socket, reinterpret_cast<sockaddr*>(&local), &length);
    listener = static_cast<std::uint64_t>(socket);
    return ntohs(local.sin_port);
}

}  // namespace

TlsClientProxy::TlsClientProxy(TlsClientOptions options)
    : m_options(std::move(options)) {}

TlsClientProxy::~TlsClientProxy() {
    m_stopping.store(true);
    closeSocket(m_listener);
    if (m_thread.joinable()) {
        m_thread.join();
    }
    if (m_context != nullptr && g_api.SSL_CTX_free != nullptr) {
        g_api.SSL_CTX_free(m_context);
    }
}

Result<void> TlsClientProxy::start() {
    std::string error;
    if (!ensureOpenSsl(error)) {
        return Result<void>::failure(error);
    }
    m_context = g_api.SSL_CTX_new(g_api.TLS_client_method());
    if (m_context == nullptr) {
        return Result<void>::failure(sslErrorText("创建 TLS 客户端上下文"));
    }
    g_api.SSL_CTX_ctrl(m_context, 123, kTls12, nullptr);
    g_api.SSL_CTX_set_cipher_list(m_context, "ECDHE+AESGCM:ECDHE+CHACHA20");
    if (!m_options.insecure) {
        g_api.SSL_CTX_set_verify(m_context, kVerifyPeer, nullptr);
        const bool loaded =
            !m_options.caFile.empty()
                ? g_api.SSL_CTX_load_verify_locations(m_context,
                                                       m_options.caFile.c_str(), nullptr) == 1
                : g_api.SSL_CTX_set_default_verify_paths(m_context) == 1;
        if (!loaded) {
            return Result<void>::failure(
                "无法加载 TLS CA 证书，请检查 tlsCaFile 配置");
        }
    } else {
        g_api.SSL_CTX_set_verify(m_context, kVerifyNone, nullptr);
    }

    m_localPort = bindListener("127.0.0.1", 0, m_listener, error);
    if (m_localPort == 0) {
        return Result<void>::failure(error);
    }
    m_thread = std::thread([this]() { acceptLoop(); });
    spdlog::info("TLS 客户端代理监听 127.0.0.1:{} -> {}:{}", m_localPort,
                 m_options.serverHost, m_options.serverPort);
    return Result<void>{};
}

void TlsClientProxy::acceptLoop() {
    while (!m_stopping.load()) {
        sockaddr_in peer{};
        int length = sizeof(peer);
        const SOCKET client = ::accept(
            static_cast<SOCKET>(m_listener), reinterpret_cast<sockaddr*>(&peer),
            &length);
        if (client == INVALID_SOCKET) {
            if (!m_stopping.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }
        std::thread([this, client]() {
            handleClient(reinterpret_cast<void*>(static_cast<std::uintptr_t>(client)));
        }).detach();
    }
}

void TlsClientProxy::handleClient(void* clientSocketPointer) {
    const std::uint64_t clientSocket =
        static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(clientSocketPointer));
    setSocketTimeout(clientSocket, 15);
    std::string error;
    const std::uint64_t serverSocket = connectTcp(
        m_options.serverHost, m_options.serverPort, error);
    if (serverSocket == static_cast<std::uint64_t>(~0ull)) {
        spdlog::warn("TLS 客户端代理: {}", error);
        ::closesocket(static_cast<SOCKET>(clientSocket));
        return;
    }
    setSocketTimeout(serverSocket, 15);
    void* ssl = g_api.SSL_new(m_context);
    if (ssl == nullptr || g_api.SSL_set_fd(ssl, static_cast<int>(serverSocket)) != 1) {
        spdlog::warn("TLS 客户端代理: SSL 对象创建失败");
        ::closesocket(static_cast<SOCKET>(serverSocket));
        ::closesocket(static_cast<SOCKET>(clientSocket));
        return;
    }
    std::string serverName = m_options.serverName.empty()
                                 ? m_options.serverHost
                                 : m_options.serverName;
    if (!m_options.insecure) {
        if (g_api.SSL_set1_host(ssl, serverName.c_str()) != 1) {
            spdlog::warn("TLS 客户端代理: 无法设置证书主机名校验");
        }
        g_api.SSL_ctrl(ssl, kSslCtrlSetSni, kNameTypeHost,
                       const_cast<char*>(serverName.c_str()));
    }
    if (!sslHandshake(ssl, false, error)) {
        spdlog::warn("TLS 客户端代理: {}", error);
        g_api.SSL_free(ssl);
        ::closesocket(static_cast<SOCKET>(serverSocket));
        ::closesocket(static_cast<SOCKET>(clientSocket));
        return;
    }
    if (g_api.SSL_get_verify_result(ssl) != 0) {
        const long verify = g_api.SSL_get_verify_result(ssl);
        spdlog::warn("TLS 证书校验失败: {}",
                     g_api.X509_verify_cert_error_string != nullptr
                         ? g_api.X509_verify_cert_error_string(verify)
                         : "证书不受信任");
        g_api.SSL_shutdown(ssl);
        g_api.SSL_free(ssl);
        ::closesocket(static_cast<SOCKET>(serverSocket));
        ::closesocket(static_cast<SOCKET>(clientSocket));
        return;
    }
    setSocketTimeout(clientSocket, 3600);
    setSocketTimeout(serverSocket, 3600);
    pumpTunnel(serverSocket, ssl, clientSocket);
    g_api.SSL_shutdown(ssl);
    g_api.SSL_free(ssl);
    ::closesocket(static_cast<SOCKET>(serverSocket));
    ::closesocket(static_cast<SOCKET>(clientSocket));
}

TlsServerProxy::TlsServerProxy(std::string listenAddress, std::uint16_t publicPort,
                               std::string internalHost, std::uint16_t internalPort,
                               std::string certFile, std::string keyFile)
    : m_listenAddress(std::move(listenAddress)),
      m_publicPort(publicPort),
      m_internalHost(std::move(internalHost)),
      m_internalPort(internalPort),
      m_certFile(std::move(certFile)),
      m_keyFile(std::move(keyFile)) {}

TlsServerProxy::~TlsServerProxy() {
    m_stopping.store(true);
    closeSocket(m_listener);
    if (m_thread.joinable()) {
        m_thread.join();
    }
    if (m_context != nullptr && g_api.SSL_CTX_free != nullptr) {
        g_api.SSL_CTX_free(m_context);
    }
}

Result<void> TlsServerProxy::start() {
    std::string error;
    if (!ensureOpenSsl(error)) {
        return Result<void>::failure(error);
    }
    m_context = g_api.SSL_CTX_new(g_api.TLS_server_method());
    if (m_context == nullptr) {
        return Result<void>::failure(sslErrorText("创建 TLS 服务端上下文"));
    }
    g_api.SSL_CTX_ctrl(m_context, 123, kTls12, nullptr);
    g_api.SSL_CTX_set_cipher_list(m_context, "ECDHE+AESGCM:ECDHE+CHACHA20");
    if (g_api.SSL_CTX_use_certificate_file(m_context, m_certFile.c_str(),
                                           kFileTypePem) != 1) {
        return Result<void>::failure("无法加载 TLS 证书: " + m_certFile);
    }
    if (g_api.SSL_CTX_use_PrivateKey_file(m_context, m_keyFile.c_str(),
                                          kFileTypePem) != 1) {
        return Result<void>::failure("无法加载 TLS 私钥: " + m_keyFile);
    }
    if (g_api.SSL_CTX_check_private_key(m_context) != 1) {
        return Result<void>::failure("TLS 证书与私钥不匹配");
    }

    std::uint64_t listener = static_cast<std::uint64_t>(~0ull);
    const std::uint16_t boundPort =
        bindListener(m_listenAddress, m_publicPort, listener, error);
    if (boundPort == 0) {
        return Result<void>::failure(error);
    }
    m_listener = listener;
    m_thread = std::thread([this]() { acceptLoop(); });
    spdlog::info("TLS 公网入口 0.0.0.0:{} -> {}:{}", m_publicPort,
                 m_internalHost, m_internalPort);
    return Result<void>{};
}

void TlsServerProxy::acceptLoop() {
    while (!m_stopping.load()) {
        sockaddr_in peer{};
        int length = sizeof(peer);
        const SOCKET client = ::accept(
            static_cast<SOCKET>(m_listener), reinterpret_cast<sockaddr*>(&peer),
            &length);
        if (client == INVALID_SOCKET) {
            if (!m_stopping.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }
        std::thread([this, client]() {
            handleClient(reinterpret_cast<void*>(static_cast<std::uintptr_t>(client)));
        }).detach();
    }
}

void TlsServerProxy::handleClient(void* clientSocketPointer) {
    const std::uint64_t clientSocket =
        static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(clientSocketPointer));
    setSocketTimeout(clientSocket, 15);
    void* ssl = g_api.SSL_new(m_context);
    if (ssl == nullptr || g_api.SSL_set_fd(ssl, static_cast<int>(clientSocket)) != 1) {
        ::closesocket(static_cast<SOCKET>(clientSocket));
        return;
    }
    std::string error;
    if (!sslHandshake(ssl, true, error)) {
        spdlog::warn("TLS 服务端握手: {}", error);
        g_api.SSL_free(ssl);
        ::closesocket(static_cast<SOCKET>(clientSocket));
        return;
    }
    const std::uint64_t internalSocket =
        connectTcp(m_internalHost, m_internalPort, error);
    if (internalSocket == static_cast<std::uint64_t>(~0ull)) {
        spdlog::warn("TLS 服务端代理: {}", error);
        g_api.SSL_shutdown(ssl);
        g_api.SSL_free(ssl);
        ::closesocket(static_cast<SOCKET>(clientSocket));
        return;
    }
    setSocketTimeout(clientSocket, 3600);
    setSocketTimeout(internalSocket, 3600);
    pumpTunnel(clientSocket, ssl, internalSocket);
    g_api.SSL_shutdown(ssl);
    g_api.SSL_free(ssl);
    ::closesocket(static_cast<SOCKET>(clientSocket));
    ::closesocket(static_cast<SOCKET>(internalSocket));
}

}  // namespace ra::common
