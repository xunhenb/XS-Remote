#include <algorithm>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>
#include <shellapi.h>
#include <spdlog/spdlog.h>

#include "ra/common/Logging.h"
#include "ra/common/Paths.h"
#include "ra/common/Text.h"
#include "ra/common/TlsProxy.h"
#include "ra/server/AdminHttpServer.h"
#include "ra/server/ServerApp.h"
#include "ra/server/ServerOptions.h"

#ifndef RA_VERSION
#define RA_VERSION "1.1.0"
#endif

namespace {

class LoggingGuard {
public:
    LoggingGuard() = default;
    ~LoggingGuard() { ra::common::shutdownLogging(); }
    LoggingGuard(const LoggingGuard&) = delete;
    LoggingGuard& operator=(const LoggingGuard&) = delete;
};

bool hasConsole() {
    return ::GetConsoleWindow() != nullptr;
}

void attachConsole() {
    if (hasConsole()) {
        return;
    }
    if (::AllocConsole() == FALSE) {
        return;
    }
    FILE* stream = nullptr;
    freopen_s(&stream, "CONOUT$", "w", stdout);
    freopen_s(&stream, "CONOUT$", "w", stderr);
    freopen_s(&stream, "CONIN$", "r", stdin);
    ::SetConsoleTitleW(L"XS Remote Server");
    std::ios::sync_with_stdio();
}

void showFatal(const std::string& message) {
    if (hasConsole()) {
        std::cerr << message << '\n';
    }
    // 以 Windows 服务（session 0）运行时弹窗没人能点，会把启动流程卡死。
    DWORD sessionId = 0;
    if (::ProcessIdToSessionId(::GetCurrentProcessId(), &sessionId) == FALSE ||
        sessionId == 0) {
        ::OutputDebugStringW(ra::common::toWide(message).c_str());
        return;
    }
    const std::wstring wide = ra::common::toWide(message);
    ::MessageBoxW(nullptr, wide.c_str(), L"XS Remote Server",
                  MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

std::string generateToken(std::size_t bytes = 24) {
    std::random_device device;
    std::uniform_int_distribution<int> distribution(0, 255);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string token;
    token.reserve(bytes * 2);
    for (std::size_t i = 0; i < bytes; ++i) {
        const int value = distribution(device);
        token.push_back(kHex[value >> 4]);
        token.push_back(kHex[value & 0x0F]);
    }
    return token;
}

// 控制台令牌：命令行优先；否则读/建 data/admin_token.txt，重启后不变。
std::string resolveAdminToken(const std::string& explicitToken,
                              const std::filesystem::path& dataDir) {
    if (!explicitToken.empty()) {
        return explicitToken;
    }
    const auto path = dataDir / L"admin_token.txt";
    std::ifstream input(path, std::ios::binary);
    if (input) {
        std::string token;
        std::getline(input, token);
        while (!token.empty() && (token.back() == '\r' || token.back() == ' ')) {
            token.pop_back();
        }
        if (token.size() >= 16) {
            return token;
        }
    }
    const std::string token = generateToken();
    std::error_code error;
    std::filesystem::create_directories(dataDir, error);
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (output) {
        output << token << "\n";
        output.flush();
    }
    spdlog::warn("网页控制台令牌已生成并写入 {}（请妥善保存）", path.string());
    return token;
}

bool interactiveSession() {
    DWORD sessionId = 0;
    return ::ProcessIdToSessionId(::GetCurrentProcessId(), &sessionId) != FALSE &&
           sessionId != 0;
}

// 用默认浏览器打开控制台。失败只记日志，不影响服务端运行。
bool openInBrowser(const std::string& url) {
    const std::wstring wide = ra::common::toWide(url);
    const HINSTANCE result =
        ::ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

// 探测控制台是否已经在运行（用于“再次双击只打开页面”）。
bool consoleReachable(const std::string& host, std::uint16_t port) {
    WSADATA data{};
    if (::WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        return false;
    }
    bool reachable = false;
    const SOCKET socketHandle = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socketHandle != INVALID_SOCKET) {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        if (::inet_pton(AF_INET, host.c_str(), &address.sin_addr) == 1) {
            u_long nonBlocking = 1;
            ::ioctlsocket(socketHandle, FIONBIO, &nonBlocking);
            ::connect(socketHandle, reinterpret_cast<sockaddr*>(&address),
                      sizeof(address));
            fd_set writeSet;
            FD_ZERO(&writeSet);
            FD_SET(socketHandle, &writeSet);
            timeval timeout{0, 250000};
            reachable = ::select(0, nullptr, &writeSet, nullptr, &timeout) > 0;
        }
        ::closesocket(socketHandle);
    }
    ::WSACleanup();
    return reachable;
}

bool isLoopback(const std::string& address) {
    return address == "127.0.0.1" || address == "localhost" || address == "::1";
}

// 取日志文件末尾若干行，给网页控制台看。
std::string tailLogFile(const std::filesystem::path& path, std::size_t lines) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return {};
    }
    input.seekg(0, std::ios::end);
    const std::streamoff size = input.tellg();
    constexpr std::streamoff kWindow = 256 * 1024;
    const std::streamoff start = size > kWindow ? size - kWindow : 0;
    input.seekg(start, std::ios::beg);
    std::string content((std::istreambuf_iterator<char>(input)),
                        std::istreambuf_iterator<char>());
    if (start > 0) {
        const auto newline = content.find('\n');
        if (newline != std::string::npos) {
            content.erase(0, newline + 1);
        }
    }
    std::vector<std::string> all;
    std::istringstream stream(content);
    std::string line;
    while (std::getline(stream, line)) {
        all.push_back(line);
    }
    const std::size_t begin = all.size() > lines ? all.size() - lines : 0;
    std::string result;
    for (std::size_t index = begin; index < all.size(); ++index) {
        result += all[index];
        result += '\n';
    }
    return result;
}

int runServer(int argc, char* argv[]) {
    using namespace ra;

    const auto commandLine = server::parseCommandLine(argc, argv);
    if (!commandLine) {
        showFatal(std::string("参数错误: ") + commandLine.error() + "\n\n" +
                  server::serverUsage());
        return 2;
    }
    if (commandLine.value().showHelp) {
        const std::string usage = server::serverUsage();
        if (hasConsole()) {
            std::cout << usage;
        } else {
            ::MessageBoxW(nullptr, common::toWide(usage).c_str(), L"XS Remote Server",
                          MB_OK | MB_SETFOREGROUND);
        }
        return 0;
    }
    if (commandLine.value().showVersion) {
        const std::string version = "XS Remote Server " + std::string(RA_VERSION);
        if (hasConsole()) {
            std::cout << version << '\n';
        } else {
            ::MessageBoxW(nullptr, common::toWide(version).c_str(), L"XS Remote Server",
                          MB_OK | MB_SETFOREGROUND);
        }
        return 0;
    }

    const auto paths = common::resolveAppPaths();
    if (!paths) {
        showFatal("无法解析应用目录: " + paths.error());
        return 1;
    }

    const bool consoleAttached = hasConsole();
    common::LoggerOptions loggerOptions;
    loggerOptions.name = "ra.server";
    loggerOptions.file = paths.value().logDir / L"server.log";
    loggerOptions.console = consoleAttached;
#ifndef NDEBUG
    loggerOptions.level = spdlog::level::debug;
#else
    loggerOptions.level = spdlog::level::info;
#endif

    const auto loggerReady = common::initializeLogging(loggerOptions);
    if (!loggerReady) {
        showFatal("日志初始化失败: " + loggerReady.error());
        return 1;
    }

    LoggingGuard loggingGuard;

    spdlog::info("XS Remote Server {} 启动（无控制台窗口，管理请用网页控制台）", RA_VERSION);
    spdlog::info("data directory: {}", paths.value().dataDir.string());
    spdlog::info("log directory:  {}", paths.value().logDir.string());

    try {
        auto options = commandLine.value().options;
        std::unique_ptr<common::TlsServerProxy> tlsProxy;
        if (!options.tlsCertFile.empty() || !options.tlsKeyFile.empty()) {
            if (options.tlsCertFile.empty() || options.tlsKeyFile.empty()) {
                spdlog::critical("TLS 需要同时提供 --tls-cert 和 --tls-key");
                showFatal("TLS 需要同时提供 --tls-cert 和 --tls-key");
                return 1;
            }
            const std::uint16_t publicPort = options.port;
            const std::uint16_t internalPort =
                options.internalPort != 0
                    ? options.internalPort
                    : static_cast<std::uint16_t>(publicPort + 100);
            options.bindAddress = "127.0.0.1";
            options.port = internalPort;
            if (options.relayPort == 0) {
                options.relayPort = static_cast<std::uint16_t>(publicPort + 1);
            }
            tlsProxy = std::make_unique<common::TlsServerProxy>(
                "0.0.0.0", publicPort, "127.0.0.1", internalPort,
                options.tlsCertFile, options.tlsKeyFile);
        }

        // 控制台地址与令牌（令牌文件不存在时会创建）。
        const std::string adminDisplayHost =
            (options.adminBind == "0.0.0.0" || options.adminBind == "::")
                ? std::string("127.0.0.1")
                : options.adminBind;
        std::string adminToken;
        std::string adminUrlSuffix;
        if (options.adminPort != 0) {
            adminToken = resolveAdminToken(options.adminToken, paths.value().dataDir);
            adminUrlSuffix = adminToken.empty() ? std::string{} : ("?token=" + adminToken);
        }

        // 已经有一个实例在跑：不再重复启动，直接把控制台页面打开。
        if (options.adminPort != 0 && options.openConsole && interactiveSession() &&
            consoleReachable(adminDisplayHost, options.adminPort)) {
            const std::string url = "http://" + adminDisplayHost + ":" +
                                    std::to_string(options.adminPort) + "/" +
                                    adminUrlSuffix;
            spdlog::info("检测到服务端已在运行，直接打开控制台: {}", url);
            if (!openInBrowser(url)) {
                spdlog::warn("打开浏览器失败，请手动访问 {}", url);
            }
            return 0;
        }

        server::ServerApp app(options, paths.value());
        const auto started = app.start();
        if (!started) {
            spdlog::critical("server start failed: {}", started.error());
            showFatal("服务端启动失败: " + started.error());
            return 1;
        }
        if (tlsProxy) {
            const auto proxyStarted = tlsProxy->start();
            if (!proxyStarted) {
                spdlog::critical("TLS 公网入口启动失败: {}", proxyStarted.error());
                showFatal("TLS 公网入口启动失败: " + proxyStarted.error());
                return 1;
            }
        }

        // 网页控制台：默认只开在本机，绑到公网地址时强制要求令牌。
        std::unique_ptr<server::AdminHttpServer> admin;
        if (options.adminPort != 0) {
            admin = std::make_unique<server::AdminHttpServer>(options.adminBind,
                                                             options.adminPort, adminToken);
            admin->setHandlers(
                [&app]() { return app.adminSnapshot(); },
                [&app](const std::string& command) { return app.runAdminCommand(command); },
                [&app]() { app.requestStop(); },
                [logPath = paths.value().logDir / L"server.log"](std::size_t lines) {
                    return tailLogFile(logPath, lines);
                });
            const auto adminStarted = admin->start();
            if (!adminStarted) {
                spdlog::warn("网页控制台启动失败: {}", adminStarted.error());
            } else {
                const std::string url = "http://" + adminDisplayHost + ":" +
                                        std::to_string(admin->port()) + "/" +
                                        adminUrlSuffix;
                spdlog::info("网页控制台: {}", url);
                if (consoleAttached) {
                    std::cout << "网页控制台: " << url << '\n';
                }
                // 双击启动（交互式会话）时自动用默认浏览器打开。
                if (options.openConsole && interactiveSession()) {
                    if (openInBrowser(url)) {
                        spdlog::info("已用默认浏览器打开控制台");
                    } else {
                        spdlog::warn("打开浏览器失败，请手动访问 {}", url);
                    }
                }
            }
        }

        app.run();

        if (admin) {
            admin->stop();
        }
    } catch (const std::exception& ex) {
        spdlog::critical("fatal server error: {}", ex.what());
        showFatal(std::string("服务端异常退出: ") + ex.what());
        return 1;
    } catch (...) {
        spdlog::critical("fatal unknown server error");
        showFatal("服务端异常退出（未知错误）");
        return 1;
    }

    spdlog::info("XS Remote Server 已停止");
    return 0;
}

std::vector<std::string> commandLineArguments() {
    int count = 0;
    LPWSTR* wide = ::CommandLineToArgvW(::GetCommandLineW(), &count);
    std::vector<std::string> result;
    if (wide == nullptr) {
        return result;
    }
    result.reserve(static_cast<std::size_t>(count));
    for (int index = 0; index < count; ++index) {
        result.push_back(ra::common::toUtf8(wide[index]));
    }
    ::LocalFree(wide);
    return result;
}

}  // namespace

int WINAPI WinMain(HINSTANCE /*instance*/, HINSTANCE /*previousInstance*/,
                   LPSTR /*commandLine*/, int /*showCommand*/) {
    std::vector<std::string> arguments = commandLineArguments();
    // --console 才会额外开一个命令行窗口；默认完全无窗口。
    for (const auto& argument : arguments) {
        if (argument == "--console") {
            attachConsole();
            break;
        }
    }
    std::vector<char*> argv;
    argv.reserve(arguments.size());
    for (auto& argument : arguments) {
        argv.push_back(argument.data());
    }
    return runServer(static_cast<int>(argv.size()), argv.data());
}

// 控制台子系统构建（例如用 MSVC 直接调试）时仍然可用。
int main(int argc, char* argv[]) {
    return runServer(argc, argv);
}
