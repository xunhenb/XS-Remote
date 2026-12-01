#include "ra/client/ClientApp.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <exception>
#include <filesystem>
#include <iterator>
#include <string>
#include <thread>
#include <utility>

#include <Windows.h>
#include <commdlg.h>
#include <objbase.h>
#include <shlobj.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include "ra/common/Crypto.h"
#include "ra/common/Logging.h"
#include "ra/common/Paths.h"
#include "ra/common/TlsProxy.h"
#include "ra/common/Text.h"
#include "VideoTexture.h"
#include "ui/BackgroundRenderer.h"
#include "files/FileTransferService.h"
#include "session/RemoteSession.h"

#ifndef RA_VERSION
#define RA_VERSION "0.2.0"
#endif

namespace ra::client {
namespace {

std::string trimIpEntry(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n,;");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = value.find_last_not_of(" \t\r\n,;");
    return value.substr(first, last - first + 1);
}

bool parseIpv4(const std::string& text, std::uint32_t& output) {
    unsigned int a = 0, b = 0, c = 0, d = 0;
    char extra = '\0';
    if (std::sscanf(text.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4) {
        return false;
    }
    if (a > 255 || b > 255 || c > 255 || d > 255) {
        return false;
    }
    output = (a << 24) | (b << 16) | (c << 8) | d;
    return true;
}

bool isIpAllowed(const std::string& whitelist, const std::string& ip) {
    if (trimIpEntry(whitelist).empty()) {
        return true;
    }
    std::uint32_t address = 0;
    const bool validIp = parseIpv4(ip, address);
    std::size_t start = 0;
    while (start < whitelist.size()) {
        const auto end = whitelist.find_first_of(",;\n", start);
        const std::string entry =
            trimIpEntry(whitelist.substr(start, end == std::string::npos ? end : end - start));
        start = end == std::string::npos ? whitelist.size() : end + 1;
        if (entry.empty()) {
            continue;
        }
        if (entry == "*") {
            return true;
        }
        const auto slash = entry.find('/');
        if (slash != std::string::npos) {
            std::uint32_t network = 0;
            int bits = 0;
            if (validIp && parseIpv4(entry.substr(0, slash), network) &&
                std::sscanf(entry.c_str() + slash + 1, "%d", &bits) == 1 &&
                bits >= 0 && bits <= 32) {
                const std::uint32_t mask =
                    bits == 0 ? 0u : (0xFFFFFFFFu << (32 - bits));
                if ((address & mask) == (network & mask)) {
                    return true;
                }
            }
            continue;
        }
        if (!entry.empty() && entry.back() == '*') {
            if (ip.rfind(entry.substr(0, entry.size() - 1), 0) == 0) {
                return true;
            }
            continue;
        }
        if (entry == ip) {
            return true;
        }
    }
    return false;
}

constexpr int kInitialWindowWidth = 1180;
constexpr int kInitialWindowHeight = 760;
constexpr int kIdleSleepMilliseconds = 8;
constexpr auto kHeartbeatInterval = std::chrono::seconds(10);
constexpr auto kReconnectInterval = std::chrono::seconds(3);

void applyTheme(bool dark, std::uint32_t accentColor) {
    if (dark) {
        ImGui::StyleColorsDark();
    } else {
        ImGui::StyleColorsLight();
    }

    const float accentR = ((accentColor >> 16) & 0xFF) / 255.0f;
    const float accentG = ((accentColor >> 8) & 0xFF) / 255.0f;
    const float accentB = (accentColor & 0xFF) / 255.0f;

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 14.0f;
    style.ChildRounding = 10.0f;
    style.FrameRounding = 6.0f;
    style.PopupRounding = 8.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding = 6.0f;
    style.WindowPadding = ImVec2(20.0f, 18.0f);
    style.FramePadding = ImVec2(12.0f, 8.0f);
    style.ItemSpacing = ImVec2(10.0f, 9.0f);
    style.WindowBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.GrabMinSize = 10.0f;

    const ImVec4 accent(accentR, accentG, accentB, 1.0f);
    style.Colors[ImGuiCol_CheckMark] = accent;
    style.Colors[ImGuiCol_SliderGrab] = accent;
    style.Colors[ImGuiCol_SliderGrabActive] = ImVec4(
        std::min(1.0f, accentR + 0.15f), std::min(1.0f, accentG + 0.15f),
        std::min(1.0f, accentB + 0.15f), 1.0f);

    if (dark) {
        style.Colors[ImGuiCol_WindowBg] = ImVec4(0.043f, 0.055f, 0.075f, 0.98f);
        style.Colors[ImGuiCol_Border] = ImVec4(0.16f, 0.20f, 0.27f, 1.0f);
        style.Colors[ImGuiCol_FrameBg] = ImVec4(0.085f, 0.105f, 0.14f, 1.0f);
        style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.12f, 0.15f, 0.20f, 1.0f);
        style.Colors[ImGuiCol_Button] = ImVec4(0.10f, 0.14f, 0.20f, 1.0f);
        style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.14f, 0.23f, 0.35f, 1.0f);
        style.Colors[ImGuiCol_ButtonActive] = ImVec4(0.18f, 0.31f, 0.48f, 1.0f);
        style.Colors[ImGuiCol_Header] = ImVec4(0.12f, 0.18f, 0.27f, 1.0f);
        style.Colors[ImGuiCol_Text] = ImVec4(0.90f, 0.93f, 0.97f, 1.0f);
        style.Colors[ImGuiCol_TextDisabled] = ImVec4(0.47f, 0.54f, 0.64f, 1.0f);
    } else {
        style.Colors[ImGuiCol_WindowBg] = ImVec4(0.96f, 0.97f, 0.99f, 0.98f);
        style.Colors[ImGuiCol_Border] = ImVec4(0.80f, 0.83f, 0.88f, 1.0f);
        style.Colors[ImGuiCol_FrameBg] = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        style.Colors[ImGuiCol_Button] = ImVec4(0.90f, 0.93f, 0.97f, 1.0f);
        style.Colors[ImGuiCol_Text] = ImVec4(0.10f, 0.13f, 0.18f, 1.0f);
        style.Colors[ImGuiCol_TextDisabled] = ImVec4(0.42f, 0.47f, 0.55f, 1.0f);
    }
}

void loadDefaultFont() {
    ImGuiIO& io = ImGui::GetIO();
    wchar_t windowsDirectory[MAX_PATH]{};
    const UINT length = ::GetWindowsDirectoryW(windowsDirectory, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        const std::filesystem::path fontDirectory =
            std::filesystem::path(windowsDirectory) / L"Fonts";
        const wchar_t* chineseFonts[] = {L"msyh.ttc", L"msyhbd.ttc", L"simhei.ttf",
                                         L"simsun.ttc"};
        for (const wchar_t* name : chineseFonts) {
            const std::filesystem::path fontPath = fontDirectory / name;
            if (!std::filesystem::exists(fontPath)) {
                continue;
            }
            ImFontConfig config;
            config.OversampleH = 2;
            config.OversampleV = 1;
            config.PixelSnapH = true;
            config.GlyphRanges = io.Fonts->GetGlyphRangesChineseSimplifiedCommon();
            if (io.Fonts->AddFontFromFileTTF(fontPath.string().c_str(), 18.0f,
                                             &config) != nullptr) {
                spdlog::info("UI font: {}", fontPath.string());
                return;
            }
        }
        const std::filesystem::path latinFont = fontDirectory / L"segoeui.ttf";
        if (io.Fonts->AddFontFromFileTTF(latinFont.string().c_str(), 18.0f) !=
            nullptr) {
            return;
        }
    }
    io.Fonts->AddFontDefault();
}

std::wstring computerName() {
    wchar_t buffer[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
    if (::GetComputerNameW(buffer, &size) == FALSE) {
        return L"Windows 设备";
    }
    return std::wstring(buffer, size);
}

std::string osDescription() {
    using RtlGetVersionFunction = LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    if (ntdll != nullptr) {
        const auto function =
            reinterpret_cast<RtlGetVersionFunction>(
                ::GetProcAddress(ntdll, "RtlGetVersion"));
        if (function != nullptr && function(&info) == 0) {
            return fmt::format("Windows {}.{} (build {})", info.dwMajorVersion,
                               info.dwMinorVersion, info.dwBuildNumber);
        }
    }
    return "Windows";
}

bool inputString(const char* label, std::string& value, ImGuiInputTextFlags flags = 0) {
    char buffer[512]{};
    std::strncpy(buffer, value.c_str(), sizeof(buffer) - 1);
    if (ImGui::InputText(label, buffer, sizeof(buffer), flags)) {
        value = buffer;
        return true;
    }
    return false;
}

void setClipboardText(const std::string& text) {
    if (::OpenClipboard(nullptr) == FALSE) {
        return;
    }
    ::EmptyClipboard();
    const std::wstring wide = common::toWide(text);
    const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory != nullptr) {
        void* target = ::GlobalLock(memory);
        if (target != nullptr) {
            std::memcpy(target, wide.c_str(), bytes);
            ::GlobalUnlock(memory);
            ::SetClipboardData(CF_UNICODETEXT, memory);
        }
    }
    ::CloseClipboard();
}

std::string getClipboardText() {
    if (::OpenClipboard(nullptr) == FALSE) {
        return {};
    }
    std::string result;
    HANDLE data = ::GetClipboardData(CF_UNICODETEXT);
    if (data != nullptr) {
        const auto* text = static_cast<const wchar_t*>(::GlobalLock(data));
        if (text != nullptr) {
            result = common::toUtf8(text);
            ::GlobalUnlock(data);
        }
    }
    ::CloseClipboard();
    return result;
}

void showStartupError(const std::wstring& message) {
    ::MessageBoxW(nullptr, message.c_str(), L"XS Remote",
                  MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

}  // namespace

ClientApp::ClientApp() = default;

ClientApp::~ClientApp() {
    shutdown();
}

int ClientApp::run(HINSTANCE instance, int showCommand) {
    const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    m_comInitialized = SUCCEEDED(comResult);
    auto paths = common::resolveAppPaths();
    if (!paths) {
        showStartupError(L"Cannot resolve application paths:\n" +
                         common::toWide(paths.error()));
        return 1;
    }

    wchar_t profileName[128]{};
    const DWORD profileLength = ::GetEnvironmentVariableW(
        L"RA_PROFILE", profileName, static_cast<DWORD>(std::size(profileName)));
    if (profileLength > 0 && profileLength < std::size(profileName)) {
        auto profiled = paths.value();
        profiled.rootDir = profiled.rootDir / L"profiles" / profileName;
        profiled.dataDir = profiled.rootDir / L"data";
        profiled.logDir = profiled.rootDir / L"logs";
        std::error_code profileError;
        std::filesystem::create_directories(profiled.dataDir, profileError);
        std::filesystem::create_directories(profiled.logDir, profileError);
        paths.value() = profiled;
    }

    common::LoggerOptions loggerOptions;
    loggerOptions.name = "ra.client";
    loggerOptions.file = paths.value().logDir / L"client.log";
    loggerOptions.console = false;
    loggerOptions.level = spdlog::level::debug;
    const auto loggerReady = common::initializeLogging(loggerOptions);
    if (!loggerReady) {
        showStartupError(L"Cannot initialize logging:\n" +
                         common::toWide(loggerReady.error()));
        return 1;
    }

    m_configPath = (paths.value().dataDir / L"client_config.json").string();
    auto config = common::loadClientConfig(m_configPath);
    if (config) {
        m_config = config.value();
    } else {
        spdlog::warn("client config load failed: {}", config.error());
    }
    if (m_config.deviceId.empty()) {
        m_config.deviceId = common::randomUuid();
    }
    if (m_config.deviceName.empty()) {
        m_config.deviceName = common::toUtf8(computerName());
    }
    m_username = m_config.username;
    m_password = m_config.rememberedPassword;
    m_rememberPassword = m_config.rememberPassword;
    m_sessionQuality = m_config.jpegQuality;
    m_sessionFps = m_config.fps;

    spdlog::info("XS Remote 客户端 {} 启动", RA_VERSION);
    int exitCode = 1;
    try {
        const auto initialized = initialize(instance, showCommand);
        if (!initialized) {
            spdlog::critical("client initialization failed: {}", initialized.error());
            showStartupError(L"XS Remote 客户端启动失败：\n" +
                             common::toWide(initialized.error()));
        } else {
            exitCode = mainLoop() ? 0 : 1;
        }
    } catch (const std::exception& ex) {
        spdlog::critical("unhandled exception: {}", ex.what());
        showStartupError(L"XS Remote 客户端异常停止：\n" +
                         common::toWide(ex.what()));
    } catch (...) {
        spdlog::critical("unknown exception");
    }

    shutdown();
    spdlog::info("XS Remote 客户端已停止");
    common::shutdownLogging();
    return exitCode;
}

common::Result<void> ClientApp::initialize(HINSTANCE instance, int showCommand) {
    auto windowResult = m_window.create(instance, kInitialWindowWidth,
                                        kInitialWindowHeight, L"XS Remote");
    if (!windowResult) {
        return windowResult;
    }
    m_window.setMessageHook(
        [this](HWND /*hwnd*/, UINT message, WPARAM wParam, LPARAM lParam) {
            constexpr UINT kTrayMessage = WM_APP + 1;
            constexpr int kDisconnectHotkey = 0x5241;
            if (message == kTrayMessage) {
                if (LOWORD(lParam) == WM_LBUTTONDBLCLK) {
                    m_window.showWindow();
                } else if (LOWORD(lParam) == WM_RBUTTONUP) {
                    showTrayMenu();
                }
                return true;
            }
            if (message == WM_HOTKEY && wParam == kDisconnectHotkey) {
                if (m_sessionActive) {
                    endSession("user_request");
                }
                m_window.showWindow();
                return true;
            }
            if (message == WM_CLOSE) {
                if (m_config.closeToTray && !m_exitRequested) {
                    m_window.hide();
                    return true;
                }
                teardownTray();
                return false;
            }
            return false;
        });
    setupTray();
    if (::RegisterHotKey(
            m_window.handle(), 0x5241, MOD_CONTROL | MOD_ALT | MOD_SHIFT, 'Q') == FALSE) {
        spdlog::warn("RegisterHotKey(Ctrl+Alt+Shift+Q) failed: {}", ::GetLastError());
    }
    m_window.show(showCommand);

    const auto [windowWidth, windowHeight] = m_window.clientSize();
    auto rendererResult = m_renderer.initialize(
        m_window.handle(), static_cast<std::uint32_t>(windowWidth),
        static_cast<std::uint32_t>(windowHeight));
    if (!rendererResult) {
        return rendererResult;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    m_imguiContextCreated = true;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    loadDefaultFont();
    applyTheme(m_config.theme != "light", m_config.accentColor);

    if (!ImGui_ImplWin32_Init(m_window.handle())) {
        return common::Result<void>::failure("ImGui Win32 backend initialization failed");
    }
    m_imguiWin32Initialized = true;
    if (!ImGui_ImplDX11_Init(m_renderer.device(), m_renderer.context())) {
        return common::Result<void>::failure("ImGui DX11 backend initialization failed");
    }
    m_imguiDx11Initialized = true;

    m_udp = std::make_unique<common::UdpSocket>();
    auto udpResult = m_udp->openInRange(m_config.udpPortStart, m_config.udpPortEnd);
    if (!udpResult) {
        spdlog::warn("UDP open failed: {}", udpResult.error());
    }

    m_self.deviceId = m_config.deviceId;
    m_self.name = m_config.deviceName;
    m_self.os = osDescription();
    m_self.lanIp = common::UdpSocket::localIpv4();
    m_self.udpPort = m_udp ? m_udp->localPort() : 0;
    m_fileService = std::make_unique<FileTransferService>();
    const auto filePort = m_fileService->start();
    if (filePort) {
        m_self.filePort = filePort.value();
    } else {
        spdlog::warn("file transfer listener failed: {}", filePort.error());
        m_self.filePort = 0;
    }
    m_self.online = true;

    spdlog::debug("background config path='{}' blur={} overlay={}",
                 m_config.backgroundPath, m_config.blurRadius, m_config.overlayOpacity);
    m_background = std::make_unique<BackgroundRenderer>();
    const auto backgroundInit =
        m_background->initialize(m_renderer.device(), m_renderer.context());
    if (!backgroundInit) {
        spdlog::warn("background renderer init failed: {}", backgroundInit.error());
    } else if (!m_config.backgroundPath.empty()) {
        const auto backgroundLoaded = m_background->update(
            std::filesystem::path(m_config.backgroundPath), m_config.blurRadius);
        if (!backgroundLoaded) {
            spdlog::warn("background load failed: {}", backgroundLoaded.error());
        } else {
            spdlog::debug("background loaded, texture valid={}",
                         m_background->valid());
        }
    }

    if (m_config.tlsEnabled) {
        common::TlsClientOptions tlsOptions;
        tlsOptions.serverHost = m_config.serverHost;
        tlsOptions.serverPort = m_config.serverPort;
        tlsOptions.serverName = m_config.tlsServerName.empty()
                                    ? m_config.serverHost
                                    : m_config.tlsServerName;
        tlsOptions.caFile = m_config.tlsCaFile;
        tlsOptions.insecure = m_config.tlsInsecure;
        m_tlsProxy = std::make_unique<common::TlsClientProxy>(std::move(tlsOptions));
        const auto tlsStarted = m_tlsProxy->start();
        if (!tlsStarted) {
            spdlog::error("TLS 客户端代理启动失败: {}", tlsStarted.error());
            m_status = "TLS 初始化失败: " + tlsStarted.error();
            m_tlsProxy.reset();
        }
    }

    m_network = std::make_unique<NetworkClient>();
    m_network->setEventHandler([this](NetworkEvent event) {
        const std::scoped_lock lock(m_eventMutex);
        m_events.push_back(std::move(event));
    });

    m_config.deviceId = m_self.deviceId;
    m_config.deviceName = m_self.name;
    (void)common::saveClientConfig(m_configPath, m_config);
    updateAutoStart();
    connectToServer();

    spdlog::info("client initialized: device='{}' udp={} server={}:{}",
                 m_self.name, m_self.udpPort, m_config.serverHost, m_config.serverPort);
    return common::Result<void>{};
}

bool ClientApp::mainLoop() {
    while (!m_window.closed()) {
        if (!m_window.pumpMessages()) {
            break;
        }
        if (m_window.minimized()) {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(kIdleSleepMilliseconds));
            continue;
        }

        const auto [windowWidth, windowHeight] = m_window.clientSize();
        if (windowWidth <= 0 || windowHeight <= 0) {
            continue;
        }
        if (static_cast<std::uint32_t>(windowWidth) != m_renderer.width() ||
            static_cast<std::uint32_t>(windowHeight) != m_renderer.height()) {
            const auto resizeResult = m_renderer.resize(
                static_cast<std::uint32_t>(windowWidth),
                static_cast<std::uint32_t>(windowHeight));
            if (!resizeResult) {
                spdlog::error("resize failed: {}", resizeResult.error());
                return false;
            }
        }

        processNetworkEvents();

        if (m_session && !m_sessionControlled) {
            DecodedImage image;
            std::uint64_t sequence = 0;
            if (m_session->copyLatestFrame(image, sequence) &&
                sequence != m_lastVideoSequence) {
                if (!m_videoTexture) {
                    m_videoTexture = std::make_unique<VideoTexture>();
                }
                if (m_videoTexture->update(m_renderer.device(), m_renderer.context(),
                                           image)) {
                    m_lastVideoSequence = sequence;
                }
            }
        }

        pollClipboard();

        const auto now = std::chrono::steady_clock::now();
        if (m_loggedIn && m_connected && now - m_lastHeartbeat >= kHeartbeatInterval) {
            m_lastHeartbeat = now;
            m_heartbeatSentAt = now;
            m_network->send(common::SignalType::Heartbeat, nlohmann::json::object());
        }
        if (!m_connected && !m_connecting && m_autoConnect &&
            now - m_lastConnectAttempt >= kReconnectInterval) {
            connectToServer();
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        static bool layoutLogged = false;
        if (!layoutLogged) {
            layoutLogged = true;
            const ImGuiIO& debugIo = ImGui::GetIO();
            spdlog::debug("layout: display={}x{} window={}x{} viewport={}x{} fbScale={}x{} fontScale={} styleScale={}",
                         debugIo.DisplaySize.x, debugIo.DisplaySize.y,
                         m_window.clientSize().first, m_window.clientSize().second,
                         ImGui::GetMainViewport()->WorkSize.x,
                         ImGui::GetMainViewport()->WorkSize.y,
                         debugIo.DisplayFramebufferScale.x, debugIo.DisplayFramebufferScale.y,
                         debugIo.FontGlobalScale, ImGui::GetStyle().FontScaleMain);
        }
        drawUi();
        ImGui::Render();

        m_renderer.beginFrame();
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (!m_renderer.present()) {
            return false;
        }
    }
    return true;
}

void ClientApp::processNetworkEvents() {
    std::deque<NetworkEvent> events;
    {
        const std::scoped_lock lock(m_eventMutex);
        events.swap(m_events);
    }
    for (auto& event : events) {
        onNetworkEvent(std::move(event));
    }
}

void ClientApp::onNetworkEvent(NetworkEvent event) {
    using Kind = NetworkEvent::Kind;
    if (event.kind == Kind::Connected) {
        m_connected = true;
        m_connecting = false;
        m_status = "已连接到 " + m_config.serverHost + ":" +
                   std::to_string(m_config.serverPort);
        if (m_pendingLogin) {
            m_pendingLogin = false;
            submitLogin();
        } else if (!m_loggedIn && m_rememberPassword && !m_username.empty() &&
                   !m_password.empty()) {
            submitLogin();
        }
        return;
    }
    if (event.kind == Kind::Disconnected) {
        m_connected = false;
        m_connecting = false;
        if (m_loggedIn) {
            m_status = "已断开：" + event.message;
            m_loggedIn = false;
            m_screen = Screen::Login;
            endSession("disconnected");
        }
        return;
    }
    if (event.kind == Kind::Error) {
        m_connecting = false;
        m_status = event.message;
        spdlog::warn("network error: {}", event.message);
        return;
    }

    const auto& payload = event.payload;
    switch (event.type) {
        case common::SignalType::LoginResp: {
            if (payload.value("code", 0) != 0) {
                m_status = payload.value("message", std::string{"登录失败"});
                m_pendingLogin = false;
                break;
            }
            m_token = payload.value("token", std::string{});
            if (payload.contains("user")) {
                m_user = payload["user"].get<common::UserInfo>();
                m_username = m_user.username.empty() ? m_username : m_user.username;
            }
            m_devices.clear();
            for (const auto& device : payload.value("devices", nlohmann::json::array())) {
                m_devices.push_back(device.get<common::DeviceInfo>());
            }
            m_loggedIn = true;
            m_screen = Screen::Devices;
            m_pendingLogin = false;
            m_config.username = m_username;
            m_status = "当前登录：" + m_username;
            if (m_rememberPassword) {
                (void)common::saveClientConfig(m_configPath, m_config);
            }
            break;
        }
        case common::SignalType::RegisterResp:
            m_status = "注册成功，正在登录...";
            m_registerMode = false;
            submitLogin();
            break;
        case common::SignalType::DeviceList:
            m_devices.clear();
            for (const auto& device : payload.value("devices", nlohmann::json::array())) {
                m_devices.push_back(device.get<common::DeviceInfo>());
            }
            break;
        case common::SignalType::DeviceUpdate:
            if (payload.contains("device")) {
                const auto updated = payload["device"].get<common::DeviceInfo>();
                const auto iterator = std::find_if(
                    m_devices.begin(), m_devices.end(),
                    [&](const common::DeviceInfo& device) {
                        return device.deviceId == updated.deviceId;
                    });
                if (iterator != m_devices.end()) {
                    *iterator = updated;
                }
            }
            break;
        case common::SignalType::HeartbeatResp:
            if (m_heartbeatSentAt.time_since_epoch().count() != 0) {
                const auto rtt = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - m_heartbeatSentAt);
                m_lastPingMs = static_cast<float>(rtt.count());
            }
            break;
        case common::SignalType::ConnectReq: {
            if (m_sessionActive) {
                m_network->send(common::SignalType::ConnectResp,
                                nlohmann::json{{"sessionId", payload.value("sessionId", std::string{})},
                                               {"accepted", false},
                                               {"reason", "busy"}});
                break;
            }
            std::string sourceIp;
            if (payload.contains("from")) {
                const auto from = payload["from"].get<common::DeviceInfo>();
                sourceIp = !from.publicIp.empty() ? from.publicIp : from.lanIp;
                if (!isIpAllowed(m_config.allowedIps, sourceIp)) {
                    m_network->send(common::SignalType::ConnectResp,
                                    nlohmann::json{
                                        {"sessionId", payload.value("sessionId", std::string{})},
                                        {"accepted", false},
                                        {"reason", "ip_not_allowed"}});
                    m_status = "已拒绝来自 " + sourceIp +
                               "（不在 IP 白名单中）";
                    break;
                }
                m_pendingRequest.peerName = from.name;
                m_pendingRequest.peerDeviceId = from.deviceId;
            }
            m_pendingRequest.active = true;
            m_pendingRequest.sessionId = payload.value("sessionId", std::string{});
            m_pendingRequest.deadline =
                std::chrono::steady_clock::now() + std::chrono::seconds(30);
            if (!m_config.requireConsent) {
                acceptIncoming();
            }
            break;
        }
        case common::SignalType::ConnectResp: {
            const std::string state = payload.value("state", std::string{});
            if (payload.value("accepted", false)) {
                startSession(payload, payload.value("role", std::string{}) == "controlled");
            } else if (state == "ringing") {
                m_status = "等待对方接受...";
            } else {
                m_status = "会话失败：" + payload.value("reason", std::string{});
            }
            break;
        }
        case common::SignalType::Control: {
            const std::string action = payload.value("action", std::string{});
            if (action == "clipboard" && m_config.clipboardSync) {
                const std::string text = payload.value("text", std::string{});
                if (text.size() <= 256 * 1024) {
                    m_lastClipboard = text;
                    setClipboardText(text);
                }
            }
            break;
        }
        case common::SignalType::Disconnect:
            if (m_sessionActive) {
                endSession(payload.value("reason", std::string{"remote disconnect"}));
            }
            break;
        case common::SignalType::AccountUpdate:
            m_status = "账号已更新";
            break;
        case common::SignalType::Error: {
            const std::string code = payload.value("code", std::string{});
            const std::string fallback =
                payload.value("message", std::string{"服务器错误"});
            if (code == "invalid_credentials") {
                m_status = "用户名或密码错误";
            } else if (code == "account_disabled") {
                m_status = "账号已被禁用";
            } else if (code == "auth_required") {
                m_status = "请先登录";
            } else if (code == "device_offline") {
                m_status = "目标设备已离线";
            } else if (code == "session_denied") {
                m_status = "对方拒绝了远程请求";
            } else if (code == "session_timeout") {
                m_status = "远程请求超时";
            } else if (code == "rate_limited") {
                m_status = "请求过于频繁，请稍后再试";
            } else if (code == "relay_unavailable") {
                m_status = "中继服务暂不可用";
            } else if (code == "kicked") {
                m_status = "当前设备已被管理员踢下线";
            } else {
                m_status = fallback;
            }
            if (code == "session_replaced") {
                m_loggedIn = false;
                m_screen = Screen::Login;
            }
            break;
        }
        default:
            break;
    }
}

void ClientApp::connectToServer() {
    if (!m_network || m_connected || m_connecting) {
        return;
    }
    m_connecting = true;
    m_lastConnectAttempt = std::chrono::steady_clock::now();
    m_status = "正在连接 " + m_config.serverHost + ":" +
               std::to_string(m_config.serverPort) + "...";
    if (m_tlsProxy) {
        m_network->connectTo("127.0.0.1", m_tlsProxy->localPort());
    } else {
        m_network->connectTo(m_config.serverHost, m_config.serverPort);
    }
}

bool ClientApp::ensureConnected() {
    if (m_connected) {
        return true;
    }
    connectToServer();
    m_status = "正在连接服务器...";
    return false;
}

nlohmann::json ClientApp::deviceJson() const {
    return nlohmann::json{
        {"deviceId", m_self.deviceId},
        {"name", m_self.name},
        {"os", m_self.os},
        {"lanIp", m_self.lanIp},
        {"udpPort", m_self.udpPort},
        {"filePort", m_self.filePort},
    };
}

void ClientApp::submitLogin() {
    if (!ensureConnected()) {
        m_pendingLogin = true;
        return;
    }
    if (m_username.empty() || m_password.empty()) {
        m_status = "请输入用户名和密码";
        return;
    }
    const std::string authHash =
        common::deriveClientAuthHash(m_username, m_password);
    if (authHash.empty()) {
        m_status = "无法生成密码校验值";
        return;
    }
    m_network->send(common::SignalType::Login,
                    nlohmann::json{{"username", m_username},
                                   {"authHash", authHash},
                                   {"device", deviceJson()}});
    m_status = "登录中...";
}

void ClientApp::submitRegister() {
    if (!ensureConnected()) {
        m_status = "请先连接服务器再注册";
        return;
    }
    if (m_username.size() < 4 || m_username.size() > 32) {
        m_status = "Username must be 4-32 characters";
        return;
    }
    if (m_password.size() < 8) {
        m_status = "密码至少需要 8 个字符";
        return;
    }
    if (m_password != m_confirmPassword) {
        m_status = "两次输入的密码不一致";
        return;
    }
    if (m_email.find('@') == std::string::npos) {
        m_status = "请输入有效的邮箱地址";
        return;
    }
    const std::string authHash =
        common::deriveClientAuthHash(m_username, m_password);
    m_network->send(common::SignalType::Register,
                    nlohmann::json{{"username", m_username},
                                   {"email", m_email},
                                   {"authHash", authHash},
                                   {"passwordLength", m_password.size()},
                                   {"nickname", m_username}});
    m_status = "注册中...";
}

void ClientApp::logout() {
    if (m_sessionActive) {
        endSession("logout");
    }
    if (m_network && m_connected) {
        m_network->send(common::SignalType::AccountUpdate,
                        nlohmann::json{{"action", "logout"}});
        m_network->disconnect();
    }
    m_loggedIn = false;
    m_screen = Screen::Login;
    m_token.clear();
    m_devices.clear();
    m_status = "已退出登录";
}

void ClientApp::startSession(const nlohmann::json& response, bool controlled) {
    const std::string sessionId = response.value("sessionId", std::string{});
    if (sessionId.empty() || !m_udp) {
        m_status = "无法启动会话：缺少会话数据";
        return;
    }
    common::DeviceInfo peer;
    if (response.contains("peer")) {
        peer = response["peer"].get<common::DeviceInfo>();
    }

    RemoteSessionOptions options;
    options.sessionId = sessionId;
    options.serverHost = m_config.serverHost;
    options.controlled = controlled;
    options.peer = peer;
    options.udp = m_udp.get();
    options.monitorIndex = m_selectedMonitor;
    options.quality = m_sessionQuality;
    options.fps = m_sessionFps;
    options.jitterFrames = m_config.jitterFrames;
    options.captureScalePercent = m_config.captureScalePercent;
    if (response.contains("relay")) {
        options.relayPort = static_cast<std::uint16_t>(
            response["relay"].value("port", 0));
        options.relayToken = response["relay"].value("token", 0u);
    }
    options.forceRelay = response.value("forceRelay", m_config.forceRelay);

    if (m_session) {
        m_session->stop();
    }
    m_activeSessionId = sessionId;
    m_sessionPeer = peer;
    if (m_fileService) {
        const std::string fileHost =
            !peer.lanIp.empty() ? peer.lanIp : peer.publicIp;
        m_fileService->setSession(sessionId, options.relayToken, fileHost, peer.filePort);
    }
    m_session = std::make_unique<RemoteSession>(options);
    m_session->setStatusCallback([this](std::string status) {
        m_sessionStatus = std::move(status);
    });
    m_session->start();
    m_sessionActive = true;
    m_sessionControlled = controlled;
    m_lastClipboard.clear();
    m_lastClipboardPoll = std::chrono::steady_clock::now();
    updateTrayTip();
    m_lastRemoteMouseX = -1.0f;
    m_lastRemoteMouseY = -1.0f;
    m_lastKeyState.fill(false);
    m_sessionStatus = controlled ? "被控会话已连接" : "远程会话已连接";
    m_status = m_sessionStatus;
    m_pendingRequest.active = false;
    spdlog::info("session {} started as {}", sessionId,
                 controlled ? "controlled" : "controller");
}

void ClientApp::endSession(std::string reason) {
    if (m_session) {
        m_session->stop();
        m_session.reset();
    }
    if (m_sessionActive && m_network && m_connected && !m_activeSessionId.empty()) {
        // 只有本地主动断开才向服务端发 Disconnect；远端断开时无需回发。
        if (reason == "logout" || reason == "user_request") {
            m_network->send(common::SignalType::Disconnect,
                            nlohmann::json{{"sessionId", m_activeSessionId}});
        }
    }
    if (m_fileService) {
        m_fileService->clearSession();
    }
    m_sessionActive = false;
    m_activeSessionId.clear();
    m_sessionControlled = false;
    m_lastClipboard.clear();
    updateTrayTip();
    m_sessionPeer = {};
    m_lastVideoSequence = 0;
    m_lastRemoteMouseX = -1.0f;
    m_lastRemoteMouseY = -1.0f;
    m_lastKeyState.fill(false);
    if (m_videoTexture) {
        m_videoTexture->reset();
    }
    m_sessionStatus.clear();
    m_status = reason.empty() ? "会话已结束" : "会话已结束：" + reason;
}

void ClientApp::acceptIncoming() {
    if (!m_pendingRequest.active) {
        return;
    }
    m_network->send(common::SignalType::ConnectResp,
                    nlohmann::json{{"sessionId", m_pendingRequest.sessionId},
                                   {"accepted", true}});
    m_status = "正在接受远程会话...";
    m_pendingRequest.active = false;
}

void ClientApp::rejectIncoming() {
    if (!m_pendingRequest.active) {
        return;
    }
    m_network->send(common::SignalType::ConnectResp,
                    nlohmann::json{{"sessionId", m_pendingRequest.sessionId},
                                   {"accepted", false}});
    m_pendingRequest.active = false;
    m_status = "已拒绝远程请求";
}

void ClientApp::updateSelfDeviceJson() {
    m_self.name = m_config.deviceName;
    m_self.deviceId = m_config.deviceId;
    m_self.udpPort = m_udp ? m_udp->localPort() : 0;
}

void ClientApp::drawUi() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImDrawList* background = ImGui::GetBackgroundDrawList();
    const ImVec2 workMin = viewport->WorkPos;
    const ImVec2 workMax(viewport->WorkPos.x + viewport->WorkSize.x,
                         viewport->WorkPos.y + viewport->WorkSize.y);
    if (m_background && m_background->valid()) {
        background->AddImage(m_background->textureId(), workMin, workMax);
        const int alpha = static_cast<int>(
            std::clamp(m_config.overlayOpacity, 0.0f, 1.0f) * 255.0f);
        background->AddRectFilled(
            workMin, workMax,
            m_config.theme == "light" ? IM_COL32(245, 247, 250, alpha)
                                      : IM_COL32(4, 7, 13, alpha));
    } else {
        const ImU32 top = m_config.theme == "light" ? IM_COL32(238, 242, 248, 255)
                                                    : IM_COL32(7, 12, 22, 255);
        const ImU32 bottom = m_config.theme == "light" ? IM_COL32(214, 222, 234, 255)
                                                       : IM_COL32(4, 7, 13, 255);
        background->AddRectFilledMultiColor(workMin, workMax, top, top, bottom, bottom);
    }

    if (m_loggedIn) {
        drawDeviceScreen();
    } else {
        drawLoginScreen();
    }
    if (m_showSettings) {
        drawSettingsWindow();
    }
    drawIncomingRequest();
    if (m_sessionActive) {
        drawSessionOverlay();
    }
    if (m_fileService) {
        const auto progress = m_fileService->progress();
        if (progress.active) {
            m_showFileTransfer = true;
        }
    }
    drawFileTransferWindow();
    drawWindowChrome();
}

void ClientApp::drawWindowChrome() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    constexpr float kHeight = 34.0f;
    ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, kHeight), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##WindowChrome", nullptr, flags)) {
        const float width = ImGui::GetWindowWidth();
        ImGui::SetCursorPos(ImVec2(0, 0));
        ImGui::InvisibleButton("##drag",
                               ImVec2(std::max(80.0f, width - 112.0f), kHeight));
        if (ImGui::IsItemActive()) {
            m_window.startDrag();
        }

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetWindowPos();
        const ImU32 titleColor = m_sessionActive && m_sessionControlled
                                     ? IM_COL32(255, 105, 105, 255)
                                     : IM_COL32(210, 225, 245, 255);
        drawList->AddText(ImVec2(origin.x + 14, origin.y + 9), titleColor,
                          m_sessionActive ? "XS Remote  |  会话进行中"
                                          : "XS Remote");
        drawList->AddRectFilled(ImVec2(origin.x, origin.y + kHeight - 1),
                                ImVec2(origin.x + width, origin.y + kHeight),
                                IM_COL32(70, 110, 160, 180));

        ImGui::SetCursorPos(ImVec2(width - 96, 2));
        if (ImGui::Button("-", ImVec2(42, 30))) {
            m_window.minimize();
        }
        ImGui::SameLine();
        if (ImGui::Button("X", ImVec2(42, 30))) {
            m_window.requestClose();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void ClientApp::drawLoginScreen() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 cardSize(m_registerMode ? 540.0f : 480.0f, m_registerMode ? 660.0f : 570.0f);
    constexpr float kChromeHeight = 34.0f;
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x - cardSize.x) * 0.5f,
               viewport->WorkPos.y + kChromeHeight +
                   (viewport->WorkSize.y - kChromeHeight - cardSize.y) * 0.5f),
        ImGuiCond_Always);
    ImGui::SetNextWindowSize(cardSize, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.96f);
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##Login", nullptr, flags)) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.30f, 0.68f, 1.0f, 1.0f));
        ImGui::TextUnformatted(m_registerMode ? "创建账号" : "XS REMOTE");
        ImGui::PopStyleColor();
        ImGui::TextDisabled("为已授权设备提供安全远程协助");
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0, 4));

        ImGui::TextUnformatted("服务器");
        ImGui::SetNextItemWidth(-1);
        inputString("##serverHost", m_config.serverHost);
        ImGui::SetNextItemWidth(120);
        int port = m_config.serverPort;
        if (ImGui::InputInt("端口", &port, 0, 0)) {
            if (port > 0 && port <= 65535) {
                m_config.serverPort = static_cast<std::uint16_t>(port);
            }
        }
        ImGui::SameLine();
        ImGui::TextColored(
            m_connected ? ImVec4(0.3f, 0.85f, 0.45f, 1.0f)
                        : (m_connecting ? ImVec4(1.0f, 0.75f, 0.2f, 1.0f)
                                        : ImVec4(0.9f, 0.35f, 0.35f, 1.0f)),
            m_connected ? "在线" : (m_connecting ? "连接中" : "离线"));
        ImGui::Dummy(ImVec2(0, 2));

        ImGui::TextUnformatted("用户名");
        ImGui::SetNextItemWidth(-1);
        inputString("##username", m_username);
        ImGui::TextUnformatted("密码");
        ImGui::SetNextItemWidth(-1);
        inputString("##password", m_password,
                    m_showPassword ? 0 : ImGuiInputTextFlags_Password);
        if (m_registerMode) {
            ImGui::TextUnformatted("确认密码");
            ImGui::SetNextItemWidth(-1);
            inputString("##confirmPassword", m_confirmPassword,
                        m_showPassword ? 0 : ImGuiInputTextFlags_Password);
            ImGui::TextUnformatted("邮箱");
            ImGui::SetNextItemWidth(-1);
            inputString("##email", m_email);
        }
        ImGui::Checkbox("记住密码（DPAPI 加密）", &m_rememberPassword);
        ImGui::SameLine();
        ImGui::Checkbox("显示密码", &m_showPassword);

        ImGui::Dummy(ImVec2(0, 8));
        if (m_registerMode) {
            if (ImGui::Button("注册", ImVec2(-1, 40))) {
                submitRegister();
            }
            if (ImGui::Button("返回登录", ImVec2(-1, 32))) {
                m_registerMode = false;
            }
        } else {
            if (ImGui::Button("登录", ImVec2(-1, 42))) {
                submitLogin();
            }
            if (ImGui::Button("创建账号", ImVec2(-1, 32))) {
                m_registerMode = true;
                m_status.clear();
            }
        }
        ImGui::Dummy(ImVec2(0, 4));
        if (!m_status.empty()) {
            ImGui::TextWrapped("%s", m_status.c_str());
        }
        ImGui::TextDisabled("版本 %s  |  UDP %u  |  %s", RA_VERSION,
                            static_cast<unsigned>(m_self.udpPort),
                            m_self.lanIp.c_str());
    }
    ImGui::End();
}

void ClientApp::drawTopBar() {
    ImGui::TextColored(ImVec4(0.30f, 0.68f, 1.0f, 1.0f), "XS Remote");
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    ImGui::Text("%s (%s)", m_user.nickname.empty() ? m_user.username.c_str()
                                                   : m_user.nickname.c_str(),
                 m_user.username.c_str());
    ImGui::SameLine(ImGui::GetWindowWidth() - 360.0f);
    ImGui::TextColored(m_connected ? ImVec4(0.3f, 0.85f, 0.45f, 1.0f)
                                   : ImVec4(0.9f, 0.35f, 0.35f, 1.0f),
                       m_connected ? "服务器在线" : "服务器离线");
    ImGui::SameLine();
    if (ImGui::Button("设置")) {
        m_showSettings = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("退出登录")) {
        logout();
    }
}

void ClientApp::drawDeviceScreen() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    constexpr float kChromeHeight = 34.0f;
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x, viewport->WorkPos.y + kChromeHeight));
    ImGui::SetNextWindowSize(
        ImVec2(viewport->WorkSize.x, viewport->WorkSize.y - kChromeHeight));
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##Devices", nullptr, flags)) {
        drawTopBar();
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0, 4));
        ImGui::TextDisabled("我的设备");
        ImGui::SameLine(ImGui::GetWindowWidth() - 130.0f);
        if (ImGui::Button("刷新", ImVec2(110, 30))) {
            m_network->send(common::SignalType::DeviceList, nlohmann::json::object());
        }

        constexpr ImGuiTableFlags tableFlags =
            ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
            ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
        const float tableWidth = ImGui::GetContentRegionAvail().x;
        if (ImGui::BeginTable("##deviceTable", 5, tableFlags,
                              ImVec2(tableWidth, ImGui::GetContentRegionAvail().y - 90.0f))) {
            ImGui::TableSetupColumn("设备", ImGuiTableColumnFlags_WidthStretch, 2.2f);
            ImGui::TableSetupColumn("状态", ImGuiTableColumnFlags_WidthFixed, 80.0f);
            ImGui::TableSetupColumn("系统", ImGuiTableColumnFlags_WidthStretch, 1.4f);
            ImGui::TableSetupColumn("地址", ImGuiTableColumnFlags_WidthStretch, 1.2f);
            ImGui::TableSetupColumn("操作", ImGuiTableColumnFlags_WidthFixed, 220.0f);
            ImGui::TableHeadersRow();

            for (const auto& device : m_devices) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(device.name.c_str());
                if (device.deviceId == m_self.deviceId) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("（本机）");
                }
                ImGui::TableSetColumnIndex(1);
                ImGui::TextColored(device.online ? ImVec4(0.3f, 0.85f, 0.45f, 1.0f)
                                                 : ImVec4(0.5f, 0.55f, 0.62f, 1.0f),
                                   device.online ? "在线" : "离线");
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(device.os.c_str());
                ImGui::TableSetColumnIndex(3);
                ImGui::Text("%s:%u", device.lanIp.c_str(),
                            static_cast<unsigned>(device.udpPort));
                ImGui::TableSetColumnIndex(4);
                ImGui::BeginDisabled(!device.online || m_sessionActive ||
                                     device.deviceId == m_self.deviceId);
                if (ImGui::Button(("远程##" + device.deviceId).c_str(),
                                  ImVec2(100, 28))) {
                    m_network->send(
                        common::SignalType::ConnectReq,
                        nlohmann::json{{"targetDeviceId", device.deviceId},
                                       {"forceRelay", m_config.forceRelay}});
                    m_status = "正在请求远程控制 " + device.name + "...";
                }
                ImGui::SameLine();
                if (ImGui::Button(("文件##" + device.deviceId).c_str(),
                                  ImVec2(100, 28))) {
                    m_status = "文件传输仅在会话中可用";
                }
                ImGui::EndDisabled();
            }
            ImGui::EndTable();
        }

        ImGui::Dummy(ImVec2(0, 8));
        ImGui::Separator();
        ImGui::TextWrapped("%s", m_status.c_str());
        ImGui::TextDisabled("延迟 %.1f ms  |  设备 %s  |  UDP %u  |  服务器 %s:%u",
                            static_cast<double>(m_lastPingMs), m_self.name.c_str(),
                            static_cast<unsigned>(m_self.udpPort),
                            m_config.serverHost.c_str(),
                            static_cast<unsigned>(m_config.serverPort));
    }
    ImGui::End();
}

void ClientApp::drawSettingsWindow() {
    ImGui::SetNextWindowSize(ImVec2(560, 620), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("设置", &m_showSettings)) {
        ImGui::End();
        return;
    }

    if (ImGui::CollapsingHeader("设备", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextUnformatted("设备名称");
        inputString("##deviceName", m_config.deviceName);
        const std::string id = "Device ID: " + m_config.deviceId;
        ImGui::TextDisabled("%s", id.c_str());
    }
    if (ImGui::CollapsingHeader("网络", ImGuiTreeNodeFlags_DefaultOpen)) {
        inputString("服务器地址", m_config.serverHost);
        int port = m_config.serverPort;
        if (ImGui::InputInt("服务器端口", &port, 0, 0) && port > 0 && port <= 65535) {
            m_config.serverPort = static_cast<std::uint16_t>(port);
        }
        ImGui::Checkbox("启用 TLS 加密", &m_config.tlsEnabled);
        inputString("CA 证书文件（PEM）", m_config.tlsCaFile);
        inputString("证书主机名", m_config.tlsServerName);
        ImGui::Checkbox("跳过证书校验（仅调试）", &m_config.tlsInsecure);
        ImGui::TextDisabled("TLS 设置保存后需重启客户端生效");
        ImGui::Checkbox("强制中继（跳过 P2P 直连）", &m_config.forceRelay);
        int udpStart = m_config.udpPortStart;
        int udpEnd = m_config.udpPortEnd;
        if (ImGui::InputInt("UDP 起始端口", &udpStart, 0, 0) && udpStart > 0 &&
            udpStart < 65535) {
            m_config.udpPortStart = static_cast<std::uint16_t>(udpStart);
        }
        if (ImGui::InputInt("UDP 结束端口", &udpEnd, 0, 0) && udpEnd > 0 &&
            udpEnd < 65535) {
            m_config.udpPortEnd = static_cast<std::uint16_t>(udpEnd);
        }
        ImGui::SliderInt("最大码率（Mbps）", &m_config.maxBitrateMbps, 2, 200);
        ImGui::SliderInt("抖动缓冲（帧）", &m_config.jitterFrames, 0, 3);
    }
    if (ImGui::CollapsingHeader("画质", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::SliderInt("默认 JPEG 质量", &m_config.jpegQuality, 1, 100);
        const char* fpsValues[] = {"5", "15", "30", "60", "120"};
        int fpsIndex = 2;
        for (int index = 0; index < 5; ++index) {
            if (std::atoi(fpsValues[index]) == m_config.fps) {
                fpsIndex = index;
                break;
            }
        }
        if (ImGui::Combo("默认帧率", &fpsIndex, fpsValues, 5)) {
            m_config.fps = std::atoi(fpsValues[fpsIndex]);
        }
        float scale = static_cast<float>(m_config.captureScalePercent);
        if (ImGui::SliderFloat("采集缩放（%）", &scale, 50.0f, 100.0f, "%.0f")) {
            m_config.captureScalePercent = static_cast<int>(scale);
        }
    }
    if (ImGui::CollapsingHeader("外观", ImGuiTreeNodeFlags_DefaultOpen)) {
        int themeIndex = m_config.theme == "light" ? 1 : 0;
        const char* themes[] = {"黑色", "白色"};
        if (ImGui::Combo("主题", &themeIndex, themes, 2)) {
            m_config.theme = themeIndex == 1 ? "light" : "dark";
            applyTheme(themeIndex == 0, m_config.accentColor);
        }
        inputString("背景图片", m_config.backgroundPath);
        ImGui::SameLine();
        if (ImGui::Button("浏览##bg", ImVec2(80, 28))) {
            const auto files = chooseFiles();
            if (!files.empty()) {
                m_config.backgroundPath = files.front().string();
                if (m_background) {
                    (void)m_background->update(files.front(), m_config.blurRadius);
                }
            }
        }
        ImGui::SliderFloat("模糊半径", &m_config.blurRadius, 0.0f, 32.0f);
        ImGui::SliderFloat("背景遮罩", &m_config.overlayOpacity, 0.0f, 1.0f);
        float accent[3] = {
            ((m_config.accentColor >> 16) & 0xFF) / 255.0f,
            ((m_config.accentColor >> 8) & 0xFF) / 255.0f,
            (m_config.accentColor & 0xFF) / 255.0f};
        if (ImGui::ColorEdit3("强调色", accent)) {
            m_config.accentColor = (static_cast<std::uint32_t>(accent[0] * 255.0f) << 16) |
                                   (static_cast<std::uint32_t>(accent[1] * 255.0f) << 8) |
                                   static_cast<std::uint32_t>(accent[2] * 255.0f);
            applyTheme(m_config.theme != "light", m_config.accentColor);
        }
    }
    if (ImGui::CollapsingHeader("安全", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Checkbox("需要本机确认", &m_config.requireConsent);
        ImGui::Checkbox("剪贴板同步", &m_config.clipboardSync);
        inputString("IP 白名单（逗号分隔）", m_config.allowedIps);
    }
    if (ImGui::CollapsingHeader("通用")) {
        ImGui::Checkbox("开机自启", &m_config.autoStart);
        ImGui::Checkbox("最小化到托盘", &m_config.minimizeToTray);
        ImGui::Checkbox("关闭到托盘", &m_config.closeToTray);
    }

    ImGui::Dummy(ImVec2(0, 10));
    if (ImGui::Button("保存", ImVec2(120, 36))) {
        updateSelfDeviceJson();
        const auto saved = common::saveClientConfig(m_configPath, m_config);
        if (saved) {
            m_status = "设置已保存";
            updateAutoStart();
            if (m_loggedIn) {
                m_network->send(common::SignalType::DeviceUpdate,
                                nlohmann::json{{"name", m_config.deviceName}});
            }
            applyTheme(m_config.theme != "light", m_config.accentColor);
            if (m_background) {
                const auto backgroundLoaded = m_background->update(
                    std::filesystem::path(m_config.backgroundPath), m_config.blurRadius);
                if (!backgroundLoaded) {
                    m_status = "Background: " + backgroundLoaded.error();
                }
            }
        } else {
            m_status = "保存失败：" + saved.error();
        }
        m_showSettings = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("取消", ImVec2(120, 36))) {
        m_showSettings = false;
    }
    ImGui::End();
}

void ClientApp::drawIncomingRequest() {
    if (m_pendingRequest.active) {
        if (std::chrono::steady_clock::now() >= m_pendingRequest.deadline) {
            rejectIncoming();
            return;
        }
        if (!ImGui::IsPopupOpen("远程控制请求")) {
            ImGui::OpenPopup("远程控制请求");
        }
    }
    if (ImGui::BeginPopupModal("远程控制请求", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s 请求远程控制此设备。",
                    m_pendingRequest.peerName.c_str());
        const auto remaining = std::chrono::duration_cast<std::chrono::seconds>(
            m_pendingRequest.deadline - std::chrono::steady_clock::now());
        ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.2f, 1.0f),
                           "%lld 秒后自动拒绝",
                           static_cast<long long>(std::max<std::int64_t>(
                               0, remaining.count())));
        ImGui::Dummy(ImVec2(0, 8));
        if (ImGui::Button("接受", ImVec2(140, 38))) {
            acceptIncoming();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("拒绝", ImVec2(140, 38))) {
            rejectIncoming();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void ClientApp::drawSessionOverlay() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    constexpr float kChromeHeight = 34.0f;
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x, viewport->WorkPos.y + kChromeHeight));
    ImGui::SetNextWindowSize(
        ImVec2(viewport->WorkSize.x, viewport->WorkSize.y - kChromeHeight));
    ImGui::SetNextWindowBgAlpha(0.98f);
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##Session", nullptr, flags)) {
        ImGui::TextColored(ImVec4(0.3f, 0.85f, 0.45f, 1.0f),
                           m_sessionControlled ? "正在被远程控制"
                                               : "远程会话");
        ImGui::SameLine();
        ImGui::Text("|  %s", m_sessionPeer.name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("|  %s", m_sessionStatus.c_str());
        ImGui::SameLine(ImGui::GetWindowWidth() - 150.0f);
        if (ImGui::Button("断开连接", ImVec2(128, 32))) {
            endSession("user_request");
            ImGui::End();
            return;
        }

        if (!m_sessionControlled) {
            const ImGuiViewport* viewportNow = ImGui::GetMainViewport();
            (void)viewportNow;
            const SessionStats stats = m_session ? m_session->stats() : SessionStats{};
            if (stats.monitorCount > 1) {
                int monitor = std::clamp(m_selectedMonitor, 0, stats.monitorCount - 1);
                ImGui::SetNextItemWidth(130);
                if (ImGui::Combo("显示器", &monitor, [](void* /*data*/, int index) {
                        static char buffer[32];
                        std::snprintf(buffer, sizeof(buffer), "显示器 %d", index + 1);
                        return static_cast<const char*>(buffer);
                    }, nullptr, stats.monitorCount)) {
                    m_selectedMonitor = monitor;
                    if (m_session) {
                        m_session->selectMonitor(monitor);
                    }
                }
                ImGui::SameLine();
            }
            const char* fpsItems[] = {"5 FPS", "15 FPS", "30 FPS", "60 FPS", "120 FPS"};
            const int fpsValues[] = {5, 15, 30, 60, 120};
            int fpsIndex = 2;
            for (int index = 0; index < 5; ++index) {
                if (fpsValues[index] == m_sessionFps) {
                    fpsIndex = index;
                    break;
                }
            }
            ImGui::SetNextItemWidth(110);
            if (ImGui::Combo("帧率", &fpsIndex, fpsItems, 5)) {
                m_sessionFps = fpsValues[fpsIndex];
                if (m_session) {
                    m_session->setFps(m_sessionFps);
                }
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(160);
            if (ImGui::SliderInt("画质", &m_sessionQuality, 1, 100)) {
                if (m_session) {
                    m_session->setQuality(m_sessionQuality);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(m_fitToWindow ? "原始大小" : "适应窗口", ImVec2(60, 28))) {
                m_fitToWindow = !m_fitToWindow;
            }
            ImGui::SameLine();
            if (ImGui::Button("发送文件", ImVec2(100, 28))) {
                const auto paths = chooseFiles();
                std::string error;
                if (!paths.empty() && m_fileService &&
                    m_fileService->sendPaths(paths, error)) {
                    m_showFileTransfer = true;
                } else if (!error.empty()) {
                    m_status = "文件传输：" + error;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("发送文件夹", ImVec2(105, 28))) {
                const auto folder = chooseFolder();
                std::string error;
                if (!folder.empty() && m_fileService &&
                    m_fileService->sendPaths({folder}, error)) {
                    m_showFileTransfer = true;
                } else if (!error.empty()) {
                    m_status = "文件传输：" + error;
                }
            }
            ImGui::SameLine();
            ImGui::TextDisabled("会话 %s", m_activeSessionId.c_str());
        }
        ImGui::Separator();

        if (m_sessionControlled) {
            ImGui::Dummy(ImVec2(0, 80));
            ImGui::SetCursorPosX(std::max(20.0f, (ImGui::GetWindowWidth() - 620.0f) * 0.5f));
            ImGui::BeginGroup();
            ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.2f, 1.0f),
                               "此设备正在被 %s 控制",
                               m_sessionPeer.name.c_str());
            ImGui::TextWrapped(
                "所有远程输入均在本机注入。请点击“断开连接”，或"
                "按 Ctrl+Alt+Shift+Q 立即结束会话。");
            if (m_udp) {
                ImGui::TextDisabled("采集 UDP 端口：%u", static_cast<unsigned>(m_udp->localPort()));
            }
            if (ImGui::Button("发送文件给主控端", ImVec2(220, 32))) {
                const auto paths = chooseFiles();
                std::string error;
                if (!paths.empty() && m_fileService &&
                    m_fileService->sendPaths(paths, error)) {
                    m_showFileTransfer = true;
                } else if (!error.empty()) {
                    m_status = "文件传输：" + error;
                }
            }
            ImGui::EndGroup();
        } else {
            const ImVec2 available = ImGui::GetContentRegionAvail();
            const float statsHeight = 42.0f;
            ImGui::BeginChild("##RemoteViewport", ImVec2(0, available.y - statsHeight),
                              true, ImGuiWindowFlags_NoScrollbar);
            const ImVec2 childSize = ImGui::GetContentRegionAvail();
            const SessionStats stats = m_session ? m_session->stats() : SessionStats{};
            if (m_videoTexture && m_videoTexture->valid() &&
                m_videoTexture->width() > 0) {
                const float textureWidth = static_cast<float>(m_videoTexture->width());
                const float textureHeight = static_cast<float>(m_videoTexture->height());
                float scale = std::min(childSize.x / textureWidth,
                                       childSize.y / textureHeight);
                if (!m_fitToWindow) {
                    scale = 1.0f;
                }
                const ImVec2 imageSize(textureWidth * scale, textureHeight * scale);
                const ImVec2 cursor(
                    std::max(0.0f, (childSize.x - imageSize.x) * 0.5f),
                    std::max(0.0f, (childSize.y - imageSize.y) * 0.5f));
                ImGui::SetCursorPos(cursor);
                ImGui::Image(m_videoTexture->textureId(), imageSize);
                const bool hovered = ImGui::IsItemHovered();
                const ImVec2 imageMin = ImGui::GetItemRectMin();
                const ImVec2 imageMax = ImGui::GetItemRectMax();
                const ImGuiIO& io = ImGui::GetIO();
                if (hovered) {
                    const float normalizedX = std::clamp(
                        (io.MousePos.x - imageMin.x) / std::max(1.0f, imageMax.x - imageMin.x),
                        0.0f, 1.0f);
                    const float normalizedY = std::clamp(
                        (io.MousePos.y - imageMin.y) / std::max(1.0f, imageMax.y - imageMin.y),
                        0.0f, 1.0f);
                    const float pixelX = normalizedX * 65535.0f;
                    const float pixelY = normalizedY * 65535.0f;
                    if (m_session && (std::abs(pixelX - m_lastRemoteMouseX) >= 1.0f ||
                                      std::abs(pixelY - m_lastRemoteMouseY) >= 1.0f)) {
                        InputEvent event;
                        event.type = InputEventType::MouseMove;
                        event.monitor = static_cast<std::uint16_t>(m_selectedMonitor);
                        event.x = static_cast<std::int32_t>(pixelX);
                        event.y = static_cast<std::int32_t>(pixelY);
                        m_session->sendInput(event);
                        m_lastRemoteMouseX = pixelX;
                        m_lastRemoteMouseY = pixelY;
                    }
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        InputEvent event;
                        event.type = InputEventType::MouseButton;
                        event.flags = 1;
                        event.data = kMouseButtonLeft;
                        m_session->sendInput(event);
                    }
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                        InputEvent event;
                        event.type = InputEventType::MouseButton;
                        event.flags = 1;
                        event.data = kMouseButtonRight;
                        m_session->sendInput(event);
                    }
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
                        InputEvent event;
                        event.type = InputEventType::MouseButton;
                        event.flags = 1;
                        event.data = kMouseButtonMiddle;
                        m_session->sendInput(event);
                    }
                    if (io.MouseWheel != 0.0f) {
                        InputEvent event;
                        event.type = InputEventType::MouseWheel;
                        event.data = static_cast<std::int32_t>(io.MouseWheel * 120.0f);
                        m_session->sendInput(event);
                    }
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    InputEvent event;
                    event.type = InputEventType::MouseButton;
                    event.flags = 0;
                    event.data = kMouseButtonLeft;
                    m_session->sendInput(event);
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                    InputEvent event;
                    event.type = InputEventType::MouseButton;
                    event.flags = 0;
                    event.data = kMouseButtonRight;
                    m_session->sendInput(event);
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Middle)) {
                    InputEvent event;
                    event.type = InputEventType::MouseButton;
                    event.flags = 0;
                    event.data = kMouseButtonMiddle;
                    m_session->sendInput(event);
                }

                if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
                    for (int key = 1; key < 256; ++key) {
                        if (key >= VK_LBUTTON && key <= VK_XBUTTON2) {
                            continue;
                        }
                        const bool down = (::GetAsyncKeyState(key) & 0x8000) != 0;
                        if (down != m_lastKeyState[static_cast<std::size_t>(key)]) {
                            m_lastKeyState[static_cast<std::size_t>(key)] = down;
                            InputEvent event;
                            event.type = InputEventType::Key;
                            event.flags = down ? 1 : 0;
                            event.data = key;
                            m_session->sendInput(event);
                        }
                    }
                }
            } else {
                ImGui::SetCursorPos(ImVec2(childSize.x * 0.5f - 180.0f,
                                           childSize.y * 0.5f - 20.0f));
                ImGui::TextDisabled("等待远程画面...");
            }
            ImGui::EndChild();

            const SessionStats latest = m_session ? m_session->stats() : SessionStats{};
            ImGui::Text(
                "帧率 %.0f  |  码率 %.2f Mbps  |  延迟 %.1f ms  |  丢包 %.1f%%  |  %dx%d",
                static_cast<double>(latest.fps),
                static_cast<double>(latest.megabitsPerSecond),
                static_cast<double>(latest.latencyMs),
                static_cast<double>(latest.lossPercent),
                latest.width, latest.height);
        }
    }
    ImGui::End();
}

std::vector<std::filesystem::path> ClientApp::chooseFiles() {
    std::vector<wchar_t> buffer(64 * 1024, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = m_window.handle();
    dialog.lpstrFilter = L"所有文件\0*.*\0";
    dialog.lpstrFile = buffer.data();
    dialog.nMaxFile = static_cast<DWORD>(buffer.size());
    dialog.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST |
                   OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (::GetOpenFileNameW(&dialog) == FALSE) {
        return {};
    }

    std::vector<std::wstring> tokens;
    const wchar_t* cursor = buffer.data();
    while (*cursor != L'\0') {
        tokens.emplace_back(cursor);
        cursor += tokens.back().size() + 1;
    }
    if (tokens.empty()) {
        return {};
    }
    if (tokens.size() == 1) {
        return {std::filesystem::path(tokens.front())};
    }

    const std::filesystem::path directory(tokens.front());
    std::vector<std::filesystem::path> files;
    files.reserve(tokens.size() - 1);
    for (std::size_t index = 1; index < tokens.size(); ++index) {
        files.push_back(directory / tokens[index]);
    }
    return files;
}

std::filesystem::path ClientApp::chooseFolder() {
    BROWSEINFOW browse{};
    browse.hwndOwner = m_window.handle();
    browse.lpszTitle = L"选择要发送的文件夹";
    browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE idList = ::SHBrowseForFolderW(&browse);
    if (idList == nullptr) {
        return {};
    }
    wchar_t path[MAX_PATH]{};
    const bool ok = ::SHGetPathFromIDListW(idList, path) != FALSE;
    ::CoTaskMemFree(idList);
    return ok ? std::filesystem::path(path) : std::filesystem::path{};
}

void ClientApp::drawFileTransferWindow() {
    if (!m_showFileTransfer || !m_fileService) {
        return;
    }
    const auto progress = m_fileService->progress();
    ImGui::SetNextWindowSize(ImVec2(500, 220), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("文件传输", &m_showFileTransfer)) {
        ImGui::TextColored(
            progress.failed ? ImVec4(0.95f, 0.35f, 0.35f, 1.0f)
                            : ImVec4(0.3f, 0.85f, 0.45f, 1.0f),
            "%s", progress.message.empty() ? "空闲" : progress.message.c_str());
        if (!progress.currentFile.empty()) {
            ImGui::TextWrapped("%s", progress.currentFile.c_str());
        }
        const float fraction =
            progress.totalBytes == 0
                ? 0.0f
                : static_cast<float>(
                      static_cast<double>(progress.transferredBytes) /
                      static_cast<double>(progress.totalBytes));
        ImGui::ProgressBar(std::clamp(fraction, 0.0f, 1.0f), ImVec2(-1, 22));
        ImGui::Text("%.1f / %.1f MB  |  %.2f MB/s",
                    static_cast<double>(progress.transferredBytes) / (1024.0 * 1024.0),
                    static_cast<double>(progress.totalBytes) / (1024.0 * 1024.0),
                    progress.bytesPerSecond / (1024.0 * 1024.0));
        if (!progress.active) {
            if (ImGui::Button("关闭", ImVec2(100, 30))) {
                m_showFileTransfer = false;
            }
        }
    }
    ImGui::End();
}

void ClientApp::updateAutoStart() {
    HKEY key = nullptr;
    const wchar_t* runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    if (::RegCreateKeyExW(HKEY_CURRENT_USER, runKey, 0, nullptr, 0,
                          KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key,
                          nullptr) != ERROR_SUCCESS) {
        spdlog::warn("autostart: cannot open HKCU Run key");
        return;
    }
    if (m_config.autoStart) {
        wchar_t executable[MAX_PATH]{};
        const DWORD length = ::GetModuleFileNameW(nullptr, executable, MAX_PATH);
        if (length == 0 || length >= MAX_PATH) {
            ::RegCloseKey(key);
            spdlog::warn("autostart: GetModuleFileNameW failed");
            return;
        }
        std::wstring command = L"\"";
        command += executable;
        command += L"\" --autostart";
        const LSTATUS status = ::RegSetValueExW(
            key, L"XS Remote", 0, REG_SZ,
            reinterpret_cast<const BYTE*>(command.c_str()),
            static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
        if (status != ERROR_SUCCESS) {
            spdlog::warn("autostart: RegSetValueExW failed: {}", status);
        }
    } else {
        const LSTATUS status = ::RegDeleteValueW(key, L"XS Remote");
        if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) {
            spdlog::warn("autostart: RegDeleteValueW failed: {}", status);
        }
    }
    ::RegCloseKey(key);
}

void ClientApp::setupTray() {
    m_trayData = {};
    m_trayData.cbSize = sizeof(m_trayData);
    m_trayData.hWnd = m_window.handle();
    m_trayData.uID = 1;
    m_trayData.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    m_trayData.uCallbackMessage = WM_APP + 1;
    m_trayData.hIcon = ::LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(m_trayData.szTip, L"XS Remote");
    m_trayAdded = ::Shell_NotifyIconW(NIM_ADD, &m_trayData) != FALSE;
    if (!m_trayAdded) {
        spdlog::warn("Shell_NotifyIconW(NIM_ADD) failed");
    }
    updateTrayTip();
}

void ClientApp::teardownTray() {
    if (m_trayAdded) {
        ::Shell_NotifyIconW(NIM_DELETE, &m_trayData);
        m_trayAdded = false;
    }
    if (m_window.handle() != nullptr) {
        ::UnregisterHotKey(m_window.handle(), 0x5241);
    }
}

void ClientApp::updateTrayTip() {
    if (!m_trayAdded) {
        return;
    }
    if (m_sessionActive) {
        wcscpy_s(m_trayData.szTip,
                 m_sessionControlled ? L"XS Remote - 正在被远程控制"
                                     : L"XS Remote - 远程会话进行中");
    } else {
        wcscpy_s(m_trayData.szTip, L"XS Remote");
    }
    m_trayData.uFlags = NIF_TIP;
    ::Shell_NotifyIconW(NIM_MODIFY, &m_trayData);
}

void ClientApp::showTrayMenu() {
    HMENU menu = ::CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }
    ::AppendMenuW(menu, MF_STRING, 1, L"打开 XS Remote");
    ::AppendMenuW(menu, MF_STRING, 2, L"断开当前会话");
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu, MF_STRING, 3, L"退出");
    POINT cursor{};
    ::GetCursorPos(&cursor);
    ::SetForegroundWindow(m_window.handle());
    const int command = ::TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, cursor.x, cursor.y, 0,
        m_window.handle(), nullptr);
    ::DestroyMenu(menu);
    ::PostMessageW(m_window.handle(), WM_NULL, 0, 0);
    if (command == 1) {
        m_window.showWindow();
    } else if (command == 2) {
        if (m_sessionActive) {
            endSession("user_request");
        }
    } else if (command == 3) {
        m_exitRequested = true;
        teardownTray();
        m_window.close();
    }
}

void ClientApp::pollClipboard() {
    const auto now = std::chrono::steady_clock::now();
    if (now - m_lastClipboardPoll < std::chrono::milliseconds(500)) {
        return;
    }
    m_lastClipboardPoll = now;
    if (!m_sessionActive || !m_config.clipboardSync || m_activeSessionId.empty() ||
        !m_network || !m_connected) {
        return;
    }
    std::string text = getClipboardText();
    if (text.empty() || text == m_lastClipboard || text.size() > 256 * 1024) {
        return;
    }
    m_lastClipboard = text;
    m_network->send(common::SignalType::Control,
                    nlohmann::json{{"sessionId", m_activeSessionId},
                                   {"action", "clipboard"},
                                   {"text", text}});
}

void ClientApp::shutdown() noexcept {
    teardownTray();
    if (m_session) {
        m_session->stop();
        m_session.reset();
    }
    if (m_network) {
        m_network->stop();
        m_network.reset();
    }
    if (m_fileService) {
        m_fileService->stop();
        m_fileService.reset();
    }
    if (m_udp) {
        m_udp->close();
        m_udp.reset();
    }
    if (m_imguiDx11Initialized) {
        ImGui_ImplDX11_Shutdown();
        m_imguiDx11Initialized = false;
    }
    if (m_imguiWin32Initialized) {
        ImGui_ImplWin32_Shutdown();
        m_imguiWin32Initialized = false;
    }
    if (m_imguiContextCreated) {
        ImGui::DestroyContext();
        m_imguiContextCreated = false;
    }
    m_renderer.shutdown();
    if (m_comInitialized) {
        ::CoUninitialize();
        m_comInitialized = false;
    }
}

}  // namespace ra::client
