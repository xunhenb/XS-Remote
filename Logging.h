#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

#include <spdlog/common.h>

#include "ra/common/Result.h"

namespace ra::common {

struct LoggerOptions {
    std::string name = "ra";
    std::filesystem::path file;
    spdlog::level::level_enum level = spdlog::level::info;
    bool console = true;
    std::size_t maxFileBytes = 5 * 1024 * 1024;
    std::size_t maxFiles = 3;
};

// 初始化全局默认 logger。调用方应在进程入口尽早调用一次。
[[nodiscard]] Result<void> initializeLogging(const LoggerOptions& options);

// 刷新并关闭 spdlog；可重复调用。
void shutdownLogging() noexcept;

}  // namespace ra::common
