#pragma once

#include <cstdint>
#include <string>

#include "ra/common/Result.h"

namespace ra::server {

struct ServerOptions {
    std::string bindAddress = "0.0.0.0";
    std::uint16_t port = 8443;
    unsigned ioThreads = 4;
    std::uint16_t internalPort = 0;
    std::uint16_t relayPort = 0;
    std::string tlsCertFile;
    std::string tlsKeyFile;

    // 网页控制台：默认只监听本机；0 表示关闭。
    std::string adminBind = "127.0.0.1";
    std::uint16_t adminPort = 8550;
    std::string adminToken;
    bool showConsole = false;
    bool noConsole = false;
    bool crashTest = false;  // 隐藏参数：触发一次崩溃，验证转储是否落盘  // --no-console：脱离控制台，纯后台运行
    bool openConsole = true;  // 双击启动时自动用默认浏览器打开控制台
};

struct ServerCommandLine {
    ServerOptions options;
    bool showHelp = false;
    bool showVersion = false;
};

// 解析 --bind/--port/--threads/--help/--version。
[[nodiscard]] common::Result<ServerCommandLine> parseCommandLine(int argc, char* argv[]);

[[nodiscard]] std::string serverUsage();

}  // namespace ra::server
