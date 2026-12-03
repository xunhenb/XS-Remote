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
#include "ra/common/Platform.h"
#include "ra/common/TlsProxy.h"
#include "ra/common/Text.h"
#include "VideoTexture.h"
#include "ui/BackgroundRenderer.h"
#include "ui/UiTheme.h"
#include "files/FileTransferService.h"
#include "session/RemoteSession.h"

#ifndef RA_VERSION
#define RA_VERSION "1.1.0"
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
    // 1.x 旧配置默认是深色 + 背景图；新界面默认纯白，老配置迁移一次。
    if (m_config.uiRevision < 1) {
        m_config.uiRevision = 1;
        m_config.theme = "light";
        m_config.useBackground = false;
    }
    // 标题栏有了真正的“最小化”按钮：默认最小化到任务栏，托盘行为可在设置里打开。
    if (m_config.uiRevision < 2) {
        m_config.uiRevision = 2;
        m_config.minimizeToTray = false;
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

    spdlog::info("XS Remote 客户端 {} 启动，平台 {}", RA_VERSION,
                 common::platformSummary());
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
    ui::LoadFonts();
    ui::ApplyTheme(m_config.theme != "light", m_config.accentColor);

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
    options.maxBitrateKbps =
        std::max(500, m_config.maxBitrateMbps * 1000);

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
    // 把本端的画质/帧率同步给被控端（被控端据此调编码器）。
    if (!controlled) {
        m_session->setQuality(m_sessionQuality);
        m_session->setFps(m_sessionFps);
    }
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
