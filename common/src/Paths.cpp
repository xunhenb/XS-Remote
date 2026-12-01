#include "ra/common/Paths.h"

#include <cstdint>
#include <memory>
#include <system_error>

#include <Windows.h>
#include <ShlObj.h>
#include <KnownFolders.h>
#include <spdlog/fmt/fmt.h>

namespace ra::common {
namespace {

struct CoTaskMemDeleter {
    void operator()(wchar_t* value) const noexcept {
        if (value != nullptr) {
            ::CoTaskMemFree(value);
        }
    }
};

using UniqueCoTaskMemString = std::unique_ptr<wchar_t, CoTaskMemDeleter>;

}  // namespace

Result<AppPaths> resolveAppPaths() {
    PWSTR rawLocalAppData = nullptr;
    const HRESULT hr = ::SHGetKnownFolderPath(
        FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &rawLocalAppData);

    UniqueCoTaskMemString localAppData(rawLocalAppData);
    if (FAILED(hr) || localAppData == nullptr) {
        return Result<AppPaths>::failure(fmt::format(
            "SHGetKnownFolderPath(LocalAppData) failed: HRESULT 0x{:08X}",
            static_cast<std::uint32_t>(hr)));
    }

    const std::filesystem::path rootDir =
        std::filesystem::path(localAppData.get()) / L"RemoteAssist";
    const std::filesystem::path dataDir = rootDir / L"data";
    const std::filesystem::path logDir = rootDir / L"logs";

    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);
    if (ec) {
        return Result<AppPaths>::failure(
            "cannot create data directory '" + dataDir.string() + "': " + ec.message());
    }

    std::filesystem::create_directories(logDir, ec);
    if (ec) {
        return Result<AppPaths>::failure(
            "cannot create log directory '" + logDir.string() + "': " + ec.message());
    }

    return AppPaths{rootDir, dataDir, logDir};
}

}  // namespace ra::common
