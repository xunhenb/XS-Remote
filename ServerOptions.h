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
