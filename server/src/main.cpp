#include <exception>
#include <iostream>
#include <string>
#include <utility>

#include <spdlog/spdlog.h>

#include "ra/common/Logging.h"
#include "ra/common/Paths.h"
#include "ra/common/TlsProxy.h"
#include <memory>
#include "ra/server/ServerApp.h"
#include "ra/server/ServerOptions.h"

#ifndef RA_VERSION
#define RA_VERSION "0.2.0"
#endif

namespace {

class LoggingGuard {
public:
    LoggingGuard() = default;
    ~LoggingGuard() { ra::common::shutdownLogging(); }
    LoggingGuard(const LoggingGuard&) = delete;
    LoggingGuard& operator=(const LoggingGuard&) = delete;
};

}  // namespace

int main(int argc, char* argv[]) {
    using namespace ra;

    const auto commandLine = server::parseCommandLine(argc, argv);
    if (!commandLine) {
        std::cerr << "Argument error: " << commandLine.error() << "\n\n"
                  << server::serverUsage();
        return 2;
    }

    if (commandLine.value().showHelp) {
        std::cout << server::serverUsage();
        return 0;
    }

    if (commandLine.value().showVersion) {
        std::cout << "XS Remote Server " << RA_VERSION << '\n';
        return 0;
    }

    const auto paths = common::resolveAppPaths();
    if (!paths) {
        std::cerr << "Cannot resolve application paths: " << paths.error() << '\n';
        return 1;
    }

    common::LoggerOptions loggerOptions;
    loggerOptions.name = "ra.server";
    loggerOptions.file = paths.value().logDir / L"server.log";
    loggerOptions.console = true;
#ifndef NDEBUG
    loggerOptions.level = spdlog::level::debug;
#else
    loggerOptions.level = spdlog::level::info;
#endif

    const auto loggerReady = common::initializeLogging(loggerOptions);
    if (!loggerReady) {
        std::cerr << "Cannot initialize logging: " << loggerReady.error() << '\n';
        return 1;
    }

    LoggingGuard loggingGuard;

    spdlog::info("XS Remote Server {} 启动", RA_VERSION);
    spdlog::info("data directory: {}", paths.value().dataDir.string());
    spdlog::info("log directory:  {}", paths.value().logDir.string());

    try {
        auto options = commandLine.value().options;
        std::unique_ptr<common::TlsServerProxy> tlsProxy;
        if (!options.tlsCertFile.empty() || !options.tlsKeyFile.empty()) {
            if (options.tlsCertFile.empty() || options.tlsKeyFile.empty()) {
                spdlog::critical("TLS 需要同时提供 --tls-cert 和 --tls-key");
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

        server::ServerApp app(options, paths.value());
        const auto started = app.start();
        if (!started) {
            spdlog::critical("server start failed: {}", started.error());
            return 1;
        }
        if (tlsProxy) {
            const auto proxyStarted = tlsProxy->start();
            if (!proxyStarted) {
                spdlog::critical("TLS 公网入口启动失败: {}", proxyStarted.error());
                return 1;
            }
        }

        app.run();
    } catch (const std::exception& ex) {
        spdlog::critical("fatal server error: {}", ex.what());
        return 1;
    } catch (...) {
        spdlog::critical("fatal unknown server error");
        return 1;
    }

    spdlog::info("XS Remote Server 已停止");
    return 0;
}
