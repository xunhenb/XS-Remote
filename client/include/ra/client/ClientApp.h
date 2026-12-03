#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <Windows.h>
#include <shellapi.h>
#include <nlohmann/json.hpp>

#include "ra/client/Dx11Context.h"
#include "ra/client/NetworkClient.h"
#include "ra/client/Win32Window.h"
#include "ra/common/Config.h"
#include "ra/common/Models.h"
#include "ra/common/Result.h"
#include "ra/common/UdpSocket.h"

namespace ra::common {
class TlsClientProxy;
}

namespace ra::client {

class VideoTexture;
class BackgroundRenderer;
class RemoteSession;
class FileTransferService;

class ClientApp {
public:
    ClientApp();
    ~ClientApp();

    ClientApp(const ClientApp&) = delete;
    ClientApp& operator=(const ClientApp&) = delete;
    ClientApp(ClientApp&&) = delete;
    ClientApp& operator=(ClientApp&&) = delete;

    [[nodiscard]] int run(HINSTANCE instance, int showCommand);

private:
    enum class Screen {
        Login,
        Devices,
    };

    struct PendingRequest {
        bool active = false;
        std::string sessionId;
        std::string peerName;
        std::string peerDeviceId;
        std::chrono::steady_clock::time_point deadline;
    };

    [[nodiscard]] common::Result<void> initialize(HINSTANCE instance, int showCommand);
    [[nodiscard]] bool mainLoop();
    void shutdown() noexcept;

    void drawUi();
    void drawLoginScreen();
    void drawDeviceScreen();
    void drawTopBar();
    void drawWindowChrome();
    void drawSettingsWindow();
    void drawIncomingRequest();
    void drawSessionOverlay();
    void drawFileTransferWindow();
    void drawDialogLayer();
    [[nodiscard]] std::vector<std::filesystem::path> chooseFiles();
    [[nodiscard]] std::filesystem::path chooseFolder();
    void setupTray();
    void teardownTray();
    void showTrayMenu();
    void updateTrayTip();
    void pollClipboard();
    void updateAutoStart();

    void processNetworkEvents();
    void onNetworkEvent(NetworkEvent event);
    void connectToServer();
    void submitLogin();
    void submitRegister();
    void logout();
    void startSession(const nlohmann::json& response, bool controlled);
    void endSession(std::string reason);
    void acceptIncoming();
    void rejectIncoming();
    void updateSelfDeviceJson();

    [[nodiscard]] nlohmann::json deviceJson() const;
    [[nodiscard]] bool ensureConnected();

    Win32Window m_window;
    Dx11Context m_renderer;

    std::unique_ptr<NetworkClient> m_network;
    std::unique_ptr<common::UdpSocket> m_udp;
    std::unique_ptr<RemoteSession> m_session;
    std::unique_ptr<FileTransferService> m_fileService;
    std::unique_ptr<common::TlsClientProxy> m_tlsProxy;
    std::unique_ptr<VideoTexture> m_videoTexture;
    std::unique_ptr<BackgroundRenderer> m_background;
    std::uint64_t m_lastVideoSequence = 0;
    common::DeviceInfo m_sessionPeer;
    std::array<bool, 256> m_lastKeyState{};
    float m_lastRemoteMouseX = -1.0f;
    float m_lastRemoteMouseY = -1.0f;
    bool m_fitToWindow = true;
    bool m_showFileTransfer = false;
    bool m_comInitialized = false;
    bool m_trayAdded = false;
    bool m_exitRequested = false;
    NOTIFYICONDATAW m_trayData{};
    std::string m_lastClipboard;
    std::chrono::steady_clock::time_point m_lastClipboardPoll{};

    common::ClientConfig m_config;
    std::string m_configPath;
    common::UserInfo m_user;
    common::DeviceInfo m_self;
    std::vector<common::DeviceInfo> m_devices;

    std::mutex m_eventMutex;
    std::deque<NetworkEvent> m_events;

    Screen m_screen = Screen::Login;
    std::string m_username;
    std::string m_password;
    std::string m_email;
    std::string m_confirmPassword;
    std::string m_status;
    std::string m_token;
    bool m_registerMode = false;
    bool m_loggedIn = false;
    bool m_connected = false;
    bool m_connecting = false;
    bool m_rememberPassword = false;
    bool m_showSettings = false;
    bool m_showPassword = false;
    bool m_pendingLogin = false;
    bool m_autoConnect = true;
    bool m_sessionActive = false;
    bool m_sessionControlled = false;
    std::string m_activeSessionId;
    bool m_fullscreenSession = false;
    float m_remoteViewZoom = 1.0f;
    PendingRequest m_pendingRequest;
    std::string m_sessionStatus;

    std::chrono::steady_clock::time_point m_lastHeartbeat{};
    std::chrono::steady_clock::time_point m_lastConnectAttempt{};
    std::chrono::steady_clock::time_point m_heartbeatSentAt{};
    float m_lastPingMs = 0.0f;

    int m_selectedMonitor = 0;
    int m_monitorCount = 1;
    int m_sessionQuality = 75;
    int m_sessionFps = 30;

    // 仅影响绘制的界面状态：屏幕切换进度、设置页当前分页与开合动画。
    int m_uiScreenId = -1;
    float m_uiScreenT = 1.0f;
    int m_settingsTab = 0;
    float m_deviceScroll = 0.0f;
    float m_settingsOpen = 0.0f;

    bool m_imguiContextCreated = false;
    bool m_imguiWin32Initialized = false;
    bool m_imguiDx11Initialized = false;
};

}  // namespace ra::client
