#include <Windows.h>

#include "ra/client/ClientApp.h"

int WINAPI WinMain(
    HINSTANCE instance, HINSTANCE /*previousInstance*/, LPSTR /*commandLine*/,
    int showCommand) {
    // Zig/MinGW 本地构建没有嵌入 app.manifest；显式开启 PerMonitorV2，
    // 保证 DXGI 输出尺寸、鼠标坐标和 ImGui 布局使用同一套物理像素。
    if (::SetProcessDpiAwarenessContext(
            DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) == FALSE) {
        ::SetProcessDPIAware();
    }
    ra::client::ClientApp application;
    return application.run(instance, showCommand);
}