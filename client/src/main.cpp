#include <Windows.h>

#include "ra/client/ClientApp.h"

int WINAPI WinMain(
    HINSTANCE instance, HINSTANCE /*previousInstance*/, LPSTR /*commandLine*/,
    int showCommand) {
    // Win7 没有 SetProcessDpiAwarenessContext，必须运行时解析，
    // 否则静态导入会让进程在 Win7 上直接起不来。
    using SetDpiAwarenessContextFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    const HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
    const auto setDpiContext = user32 != nullptr
        ? reinterpret_cast<SetDpiAwarenessContextFn>(
              ::GetProcAddress(user32, "SetProcessDpiAwarenessContext"))
        : nullptr;
    if (setDpiContext == nullptr ||
        setDpiContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) == FALSE) {
        ::SetProcessDPIAware();
    }
    ra::client::ClientApp application;
    return application.run(instance, showCommand);
}