#pragma once

#include <filesystem>

#include "ra/common/Result.h"

namespace ra::common {

// 所有可写数据放在 %LOCALAPPDATA%\RemoteAssist 下，避免安装目录只读。
struct AppPaths {
    std::filesystem::path rootDir;
    std::filesystem::path dataDir;
    std::filesystem::path logDir;
};

// 解析并创建 AppPaths。失败时返回 HRESULT 或文件系统错误信息。
[[nodiscard]] Result<AppPaths> resolveAppPaths();

}  // namespace ra::common
