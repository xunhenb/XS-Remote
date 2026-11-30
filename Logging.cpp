#include "ra/common/Logging.h"

#include <exception>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>

#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

namespace ra::common {
namespace {

constexpr const char* kLogPattern = "[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] [t:%t] %v";

}  // namespace

Result<void> initializeLogging(const LoggerOptions& options) {
    if (options.file.empty()) {
        return Result<void>::failure("log file path is empty");
    }

    std::error_code ec;
    const auto parent = options.file.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return Result<void>::failure(
                "cannot create log directory '" + parent.string() + "': " + ec.message());
        }
    }

    try {
        std::vector<spdlog::sink_ptr> sinks;
        sinks.reserve(2);

        if (options.console) {
            auto consoleSink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
            consoleSink->set_level(options.level);
            sinks.push_back(std::move(consoleSink));
        }

        auto fileSink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
            options.file.string(), options.maxFileBytes, options.maxFiles);
        fileSink->set_level(options.level);
        sinks.push_back(std::move(fileSink));

        auto logger = std::make_shared<spdlog::logger>(
            options.name, sinks.begin(), sinks.end());
        logger->set_level(options.level);
        logger->flush_on(spdlog::level::info);

        spdlog::set_default_logger(std::move(logger));
        spdlog::set_pattern(kLogPattern);
        spdlog::flush_on(spdlog::level::info);

        return Result<void>{};
    } catch (const spdlog::spdlog_ex& ex) {
        return Result<void>::failure(std::string("spdlog initialization failed: ") + ex.what());
    } catch (const std::exception& ex) {
        return Result<void>::failure(std::string("logger initialization failed: ") + ex.what());
    }
}

void shutdownLogging() noexcept {
    try {
        spdlog::shutdown();
    } catch (...) {
        // 进程退出路径禁止异常逃逸。
    }
}

}  // namespace ra::common
