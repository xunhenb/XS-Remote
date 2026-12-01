#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "codec/JpegCodec.h"
#include "input/InputCodec.h"
#include "ra/common/MediaProtocol.h"
#include "ra/common/Models.h"
#include "ra/common/UdpSocket.h"

namespace ra::client {

class DesktopDuplicator;
class InputInjector;
class KcpChannel;
class WicJpegEncoder;

struct RemoteSessionOptions {
    std::string sessionId;
    std::string serverHost;
    bool controlled = false;
    common::DeviceInfo peer;
    std::uint16_t relayPort = 0;
    std::uint32_t relayToken = 0;
    bool forceRelay = true;
    common::UdpSocket* udp = nullptr;
    int monitorIndex = 0;
    int quality = 75;
    int fps = 30;
    int jitterFrames = 1;
    int captureScalePercent = 100;
};

struct SessionStats {
    float fps = 0.0f;
    float megabitsPerSecond = 0.0f;
    float latencyMs = 0.0f;
    float lossPercent = 0.0f;
    int width = 0;
    int height = 0;
    int monitorCount = 1;
};

// 远程会话媒体层：控制端接收视频并发送输入；被控端采集/编码/发送视频，
// 接收 KCP 输入并注入。UDP socket 由 ClientApp 持有，生命周期长于会话。
class RemoteSession {
public:
    using StatusCallback = std::function<void(std::string)>;

    explicit RemoteSession(RemoteSessionOptions options);
    ~RemoteSession();

    RemoteSession(const RemoteSession&) = delete;
    RemoteSession& operator=(const RemoteSession&) = delete;

    void start();
    void stop();
    void setStatusCallback(StatusCallback callback);

    [[nodiscard]] bool active() const noexcept { return m_active.load(); }
    [[nodiscard]] bool controlled() const noexcept { return m_options.controlled; }
    [[nodiscard]] std::string status() const;

    [[nodiscard]] bool copyLatestFrame(DecodedImage& image, std::uint64_t& sequence);
    [[nodiscard]] SessionStats stats() const;
    void sendInput(const InputEvent& event);
    void setQuality(int quality);
    void setFps(int fps);
    void selectMonitor(int index);

private:
    struct FrameAssembly {
        std::uint16_t packetCount = 0;
        std::uint16_t received = 0;
        std::vector<std::vector<std::uint8_t>> packets;
        std::chrono::steady_clock::time_point createdAt;
        std::chrono::steady_clock::time_point lastPacketAt;
        int nackCount = 0;
    };

    void receiveLoop();
    void captureLoop();
    void handleDatagram(
        const common::UdpEndpoint& sender, std::span<const std::uint8_t> bytes);
    void handleVideo(std::span<const std::uint8_t> bytes);
    void handleKcp(std::span<const std::uint8_t> bytes);
    void handleNack(std::span<const std::uint8_t> bytes);
    void serviceAssemblies();
    void drainKcpMessages();
    void deliverFrame(std::vector<std::uint8_t> jpeg, std::uint64_t sendTimestampUs);
    void sendDatagram(std::span<const std::uint8_t> payload);
    void sendEnvelope(
        common::MediaPacketKind kind, std::span<const std::uint8_t> payload);
    void resendFrame(std::uint32_t frameId, const std::vector<std::uint16_t>& indices);
    void updateStats(float latencyMs, std::uint16_t quality, bool lost);
    void sendVideoFrame(std::vector<std::uint8_t> jpeg, std::uint64_t timestampUs);

    RemoteSessionOptions m_options;
    StatusCallback m_statusCallback;
    std::atomic_bool m_active{false};
    std::atomic_bool m_stopping{false};
    std::string m_status;
    mutable std::mutex m_statusMutex;

    common::UdpEndpoint m_target;
    common::UdpEndpoint m_relayTarget;
    bool m_dualPath = false;
    std::unique_ptr<KcpChannel> m_kcp;
    std::unique_ptr<DesktopDuplicator> m_capture;
    std::unique_ptr<WicJpegEncoder> m_encoder;
    std::unique_ptr<InputInjector> m_injector;  // receiver thread
    std::unique_ptr<WicJpegDecoder> m_decoder;  // receiver thread

    std::thread m_receiveThread;
    std::thread m_captureThread;

    mutable std::mutex m_frameMutex;
    DecodedImage m_latestFrame;
    std::uint64_t m_frameSequence = 0;

    mutable std::mutex m_statsMutex;
    SessionStats m_stats;

    std::mutex m_assemblyMutex;
    std::unordered_map<std::uint32_t, FrameAssembly> m_assemblies;
    std::unordered_map<std::uint32_t, std::vector<std::vector<std::uint8_t>>>
        m_sendCache;
    std::deque<std::uint32_t> m_sendCacheOrder;
    std::uint32_t m_nextFrameId = 1;
    std::atomic<int> m_quality{75};
    std::atomic<int> m_fps{30};
    std::atomic<int> m_selectedMonitor{0};

    std::atomic<std::uint64_t> m_framesInWindow{0};
    std::atomic<std::uint64_t> m_bytesInWindow{0};
    std::atomic<std::uint64_t> m_nacksInWindow{0};
    std::atomic<std::uint64_t> m_packetsInWindow{0};
    std::chrono::steady_clock::time_point m_statsWindowStart;
};

}  // namespace ra::client
