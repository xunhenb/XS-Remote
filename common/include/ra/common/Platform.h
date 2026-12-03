#pragma once

#include <string>

namespace ra::common {

struct WindowsVersionInfo {
    unsigned major = 0;
    unsigned minor = 0;
    unsigned build = 0;
};

// 用 RtlGetVersion 读真实版本（GetVersionEx 会被 manifest 欺骗）。
[[nodiscard]] WindowsVersionInfo windowsVersion();
[[nodiscard]] bool isWindows7();
[[nodiscard]] bool isWindows7OrGreater();
[[nodiscard]] bool isWindows8OrGreater();
[[nodiscard]] bool isWindows10OrGreater();

// 例："Windows 7 6.1.7601 x86" / "Windows 10 10.0.26100 x64"
[[nodiscard]] std::string platformSummary();

}  // namespace ra::common
