#include "ra/server/ServerOptions.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <thread>

#include <spdlog/fmt/fmt.h>

namespace ra::server {
namespace {

unsigned defaultIoThreads() {
    const unsigned hardware = std::thread::hardware_concurrency();
    return std::clamp(hardware == 0 ? 4u : hardware, 1u, 8u);
}

template <typename T>
bool parseUnsigned(std::string_view text, T& value) {
    if (text.empty()) {
        return false;
    }
    T parsed{};
    const auto* begin = text.data();
    const auto* end = text.data() + text.size();
    const auto result = std::from_chars(begin, end, parsed, 10);
    if (result.ec != std::errc{} || result.ptr != end) {
        return false;
    }
    value = parsed;
    return true;
}

}  // namespace

common::Result<ServerCommandLine> parseCommandLine(int argc, char* argv[]) {
    ServerCommandLine commandLine;
    commandLine.options.ioThreads = defaultIoThreads();

    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index] != nullptr ? argv[index] : "";

        if (argument == "--help" || argument == "-h") {
            commandLine.showHelp = true;
            continue;
        }
        if (argument == "--version" || argument == "-v") {
            commandLine.showVersion = true;
            continue;
        }

        if (argument == "--bind") {
            if (index + 1 >= argc) {
                return common::Result<ServerCommandLine>::failure("--bind requires an address");
            }
            commandLine.options.bindAddress = argv[++index];
            if (commandLine.options.bindAddress.empty()) {
                return common::Result<ServerCommandLine>::failure("--bind address must not be empty");
            }
            continue;
        }

        if (argument == "--port") {
            if (index + 1 >= argc) {
                return common::Result<ServerCommandLine>::failure("--port requires a number");
            }
            std::uint32_t port = 0;
            if (!parseUnsigned<std::uint32_t>(argv[++index], port) || port == 0 ||
                port > 65535) {
                return common::Result<ServerCommandLine>::failure("--port must be in [1, 65535]");
            }
            commandLine.options.port = static_cast<std::uint16_t>(port);
            continue;
        }

        if (argument == "--internal-port") {
            if (index + 1 >= argc) {
                return common::Result<ServerCommandLine>::failure("--internal-port requires a number");
            }
            std::uint32_t port = 0;
            if (!parseUnsigned<std::uint32_t>(argv[++index], port) || port == 0 ||
                port > 65535) {
                return common::Result<ServerCommandLine>::failure(
                    "--internal-port must be in [1, 65535]");
            }
            commandLine.options.internalPort = static_cast<std::uint16_t>(port);
            continue;
        }
        if (argument == "--relay-port") {
            if (index + 1 >= argc) {
                return common::Result<ServerCommandLine>::failure("--relay-port requires a number");
            }
            std::uint32_t port = 0;
            if (!parseUnsigned<std::uint32_t>(argv[++index], port) || port == 0 ||
                port > 65535) {
                return common::Result<ServerCommandLine>::failure(
                    "--relay-port must be in [1, 65535]");
            }
            commandLine.options.relayPort = static_cast<std::uint16_t>(port);
            continue;
        }
        if (argument == "--tls-cert") {
            if (index + 1 >= argc) {
                return common::Result<ServerCommandLine>::failure("--tls-cert requires a PEM file");
            }
            commandLine.options.tlsCertFile = argv[++index];
            continue;
        }
        if (argument == "--tls-key") {
            if (index + 1 >= argc) {
                return common::Result<ServerCommandLine>::failure("--tls-key requires a PEM file");
            }
            commandLine.options.tlsKeyFile = argv[++index];
            continue;
        }

        if (argument == "--admin-bind") {
            if (index + 1 >= argc) {
                return common::Result<ServerCommandLine>::failure(
                    "--admin-bind requires an address");
            }
            commandLine.options.adminBind = argv[++index];
            if (commandLine.options.adminBind.empty()) {
                return common::Result<ServerCommandLine>::failure(
                    "--admin-bind address must not be empty");
            }
            continue;
        }
        if (argument == "--admin-port") {
            if (index + 1 >= argc) {
                return common::Result<ServerCommandLine>::failure(
                    "--admin-port requires a number");
            }
            std::uint32_t port = 0;
            if (!parseUnsigned<std::uint32_t>(argv[++index], port) || port > 65535) {
                return common::Result<ServerCommandLine>::failure(
                    "--admin-port must be in [0, 65535] (0 disables the web console)");
            }
            commandLine.options.adminPort = static_cast<std::uint16_t>(port);
            continue;
        }
        if (argument == "--admin-token") {
            if (index + 1 >= argc) {
                return common::Result<ServerCommandLine>::failure(
                    "--admin-token requires a value");
            }
            commandLine.options.adminToken = argv[++index];
            continue;
        }
        if (argument == "--console") {
            commandLine.options.showConsole = true;
            continue;
        }
        if (argument == "--crash-test") {
            commandLine.options.crashTest = true;
            continue;
        }
        if (argument == "--no-console") {
            commandLine.options.noConsole = true;
            continue;
        }
        if (argument == "--no-open-console") {
            commandLine.options.openConsole = false;
            continue;
        }
        if (argument == "--open-console") {
            commandLine.options.openConsole = true;
            continue;
        }

        if (argument == "--threads") {
            if (index + 1 >= argc) {
                return common::Result<ServerCommandLine>::failure("--threads requires a number");
            }
            std::uint32_t threads = 0;
            if (!parseUnsigned<std::uint32_t>(argv[++index], threads) || threads < 1 ||
                threads > 32) {
                return common::Result<ServerCommandLine>::failure("--threads must be in [1, 32]");
            }
            commandLine.options.ioThreads = threads;
            continue;
        }

        return common::Result<ServerCommandLine>::failure(
            fmt::format("unknown argument: {}", argument));
    }

    return commandLine;
}

std::string serverUsage() {
    return
        "XS Remote Server 服务端\n"
        "\n"
        "用法: XS Remote Server.exe [选项]\n"
        "\n"
        "选项:\n"
        "  --bind <地址>          监听地址，默认 0.0.0.0\n"
        "  --port <端口>          TLS/信令公网端口，默认 8443\n"
        "  --internal-port <端口> TLS 反向代理后的本地信令端口，默认 8543\n"
        "  --relay-port <端口>   公网 UDP 中继端口，默认 8444\n"
        "  --tls-cert <PEM>       服务器证书（含完整链）\n"
        "  --tls-key <PEM>        服务器私钥\n"
        "  --threads <n>          asio 工作线程数，范围 [1, 32]\n"
        "  --admin-bind <地址>    网页控制台监听地址，默认 127.0.0.1\n"
        "  --admin-port <端口>    网页控制台端口，默认 8550，0 = 关闭\n"
        "  --admin-token <令牌>   控制台访问令牌；绑非本机地址时必须设置\n"
        "  --console              命令行窗口已默认打开；加这个参数无副作用（兼容旧脚本）\n"
        "  --no-console           不显示命令行窗口，纯后台运行（服务/无人值守）\n"
        "  --no-open-console      启动时不自动打开浏览器（服务/脚本调用时用）\n"
        "  -h, --help             显示帮助\n"
        "  -v, --version          显示版本\n"
        "\n"
        "示例:\n"
        "  XS Remote Server.exe --bind 0.0.0.0 --port 8443 --tls-cert certs\\server.crt --tls-key certs\\server.key\n"
        "\n"
        "默认无控制台窗口；管理请打开 http://127.0.0.1:8550/ 。\n"
        "日志目录: %LOCALAPPDATA%\\RemoteAssist\\logs\\server.log\n";
}

}  // namespace ra::server
