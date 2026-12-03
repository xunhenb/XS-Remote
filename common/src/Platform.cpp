#include "ra/common/Platform.h"

#include <cstdio>
#include <mutex>

#include <Windows.h>

namespace ra::common {
namespace {

using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);

WindowsVersionInfo detectVersion() {
    WindowsVersionInfo info{};
    const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    if (ntdll != nullptr) {
        const auto function =
            reinterpret_cast<RtlGetVersionFn>(::GetProcAddress(ntdll, "RtlGetVersion"));
        if (function != nullptr) {
            RTL_OSVERSIONINFOW version{};
            version.dwOSVersionInfoSize = sizeof(version);
            if (function(&version) == 0) {
                info.major = version.dwMajorVersion;
                info.minor = version.dwMinorVersion;
                info.build = version.dwBuildNumber;
                return info;
            }
        }
    }
    // 兜底：老 API，manifest 没声明 8.1+ 时仍然可用。
    OSVERSIONINFOW fallback{};
    fallback.dwOSVersionInfoSize = sizeof(fallback);
    if (::GetVersionExW(&fallback) != FALSE) {
        info.major = fallback.dwMajorVersion;
        info.minor = fallback.dwMinorVersion;
        info.build = fallback.dwBuildNumber;
    }
    return info;
}

const WindowsVersionInfo& cachedVersion() {
    static const WindowsVersionInfo info = detectVersion();
    return info;
}

std::string architectureName() {
#if defined(_M_IX86) || defined(__i386__)
    return "x86";
#elif defined(_M_X64) || defined(__x86_64__)
    return "x64";
#else
    return "unknown";
#endif
}

}  // namespace

WindowsVersionInfo windowsVersion() {
    return cachedVersion();
}

bool isWindows7() {
    const auto info = cachedVersion();
    return info.major == 6 && info.minor == 1;
}

bool isWindows7OrGreater() {
    const auto info = cachedVersion();
    return info.major > 6 || (info.major == 6 && info.minor >= 1);
}

bool isWindows8OrGreater() {
    const auto info = cachedVersion();
    return info.major > 6 || (info.major == 6 && info.minor >= 2);
}

bool isWindows10OrGreater() {
    return cachedVersion().major >= 10;
}

std::string platformSummary() {
    const auto info = cachedVersion();
    char buffer[128]{};
    std::snprintf(buffer, sizeof(buffer), "Windows %u.%u.%u %s", info.major,
                  info.minor, info.build, architectureName().c_str());
    return buffer;
}

}  // namespace ra::common
