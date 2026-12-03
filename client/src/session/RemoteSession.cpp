#include "session/RemoteSession.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <exception>
#include <span>
#include <utility>

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include "capture/DesktopDuplicator.h"
#include "codec/JpegCodec.h"
#include "codec/VideoEncoderFactory.h"
#include "input/InputInjector.h"
#include "net/KcpChannel.h"
#include "ra/common/MediaProtocol.h"

namespace ra::client {
namespace {

std::uint64_t nowMicroseconds() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

void writeU16(std::uint8_t* output, std::uint16_t value) {
    output[0] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    output[1] = static_cast<std::uint8_t>(value & 0xFF);
}

std::uint16_t readU16(const std::uint8_t* input) {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(input[0]) << 8) | input[1]);
}

std::uint32_t readU32(const std::uint8_t* input) {
    return (static_cast<std::uint32_t>(input[0]) << 24) |
           (static_cast<std::uint32_t>(input[1]) << 16) |
           (static_cast<std::uint32_t>(input[2]) << 8) |
           input[3];
}

void writeU32(std::uint8_t* output, std::uint32_t value) {
    output[0] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
    output[1] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
    output[2] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    output[3] = static_cast<std::uint8_t>(value & 0xFF);
}

// 画质 1-100 映射成码率：1080p 下 q50≈2.6Mbps、q75≈5.6Mbps、q100≈12Mbps。
int bitrateForQuality(int quality, int width, int height, int maxKbps) {
    const double pixels = static_cast<double>(std::max(1, width)) *
                          static_cast<double>(std::max(1, height));
    const double scale = std::clamp(pixels / (1920.0 * 1080.0), 0.1, 1.0);
    const double q = std::clamp(quality, 1, 100);
    const double base = 600.0 * std::pow(20.0, (q - 1.0) / 99.0);
    const int cap = maxKbps > 0 ? maxKbps : 20000;
    return std::clamp(static_cast<int>(std::lround(base * scale)), 250, cap);
}

}  // namespace

RemoteSession::RemoteSession(RemoteSessionOptions options)
    : m_options(std::move(options)),
      m_quality(m_options.quality),
      m_fps(m_options.fps),
      m_selectedMonitor(m_options.monitorIndex) {}

RemoteSession::~RemoteSession() {
    stop();
}

void RemoteSession::setStatusCallback(StatusCallback callback) {
    m_statusCallback = std::move(callback);
}

std::string RemoteSession::status() const {
    const std::scoped_lock lock(m_statusMutex);
    return m_status;
}

void RemoteSession::start() {
    if (m_active.exchange(true)) {
        return;
    }
    if (m_options.udp == nullptr || !m_options.udp->isOpen() ||
        m_options.relayToken == 0) {
        m_active.store(false);
        const std::scoped_lock lock(m_statusMutex);
        m_status = "Media transport unavailable";
        return;
    }

    m_relayTarget = common::UdpEndpoint{m_options.serverHost, m_options.relayPort};
    if (!m_options.forceRelay && !m_options.peer.lanIp.empty() &&
        m_options.peer.udpPort != 0) {
        // 视频/探测同时走直连和服务器中继：直连优先，NAT 失败时中继仍可用。
        m_target = common::UdpEndpoint{m_options.peer.lanIp, m_options.peer.udpPort};
        m_dualPath = true;
    } else {
        m_target = m_relayTarget;
        m_dualPath = false;
    }

    if (auto monitors = DesktopDuplicator::enumerateMonitors()) {
        std::scoped_lock lock(m_statsMutex);
        m_stats.monitorCount = static_cast<int>(monitors.value().size());
    }

    m_kcp = std::make_unique<KcpChannel>(
        m_options.relayToken,
        [this](std::span<const std::uint8_t> packet) {
            sendEnvelope(common::MediaPacketKind::Kcp, packet);
        });

    resetDecoderState();
    m_lastKeyframeRequest = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(1500);
    m_congestionFpsScale.store(100);
    m_cc.reset(std::min(4000, m_options.maxBitrateKbps), m_options.maxBitrateKbps);
    m_targetBitrateKbps.store(m_cc.targetKbps());
    m_rttMs.store(0);
    m_packetsSeen.store(0);
    m_missingPackets.store(0);
    m_recoveries = 0;
    m_stopping.store(false);
    m_statsWindowStart = std::chrono::steady_clock::now();
    sendEnvelope(common::MediaPacketKind::Probe, {});
    m_receiveThread = std::thread([this]() { receiveLoop(); });
    if (m_options.controlled) {
        m_captureThread = std::thread([this]() { captureLoop(); });
    }

    {
        const std::scoped_lock lock(m_statusMutex);
        m_status = m_options.controlled ? "Capturing desktop" : "Receiving remote video";
    }
    if (m_statusCallback) {
        m_statusCallback(status());
    }
    spdlog::info("session {} media started: {} -> {}:{} (token {})",
                 m_options.sessionId,
                 m_options.forceRelay ? "relay" : "direct",
                 m_target.ip, m_target.port, m_options.relayToken);
}

void RemoteSession::stop() {
    if (!m_active.exchange(false) && !m_stopping.load()) {
        return;
    }
    m_stopping.store(true);
    if (m_receiveThread.joinable()) {
        m_receiveThread.join();
    }
    if (m_captureThread.joinable()) {
        m_captureThread.join();
    }

    m_kcp.reset();
    m_capture.reset();
    m_encoder.reset();
    m_injector.reset();
    m_decoder.reset();

    {
        const std::scoped_lock lock(m_frameMutex);
        m_latestFrame = {};
        ++m_frameSequence;
    }
    {
        const std::scoped_lock lock(m_assemblyMutex);
        m_assemblies.clear();
        m_sendCache.clear();
        m_sendCacheOrder.clear();
    }
    resetDecoderState();
    {
        const std::scoped_lock lock(m_statusMutex);
        m_status = "Session stopped";
    }
    spdlog::info("session {} media stopped", m_options.sessionId);
}

bool RemoteSession::copyLatestFrame(
    DecodedImage& image, std::uint64_t& sequence) {
    const std::scoped_lock lock(m_frameMutex);
    if (m_latestFrame.bgra.empty()) {
        return false;
    }
    image = m_latestFrame;
    sequence = m_frameSequence;
    return true;
}

SessionStats RemoteSession::stats() const {
    const std::scoped_lock lock(m_statsMutex);
    return m_stats;
}

void RemoteSession::setQuality(int quality) {
    const int clamped = std::clamp(quality, 1, 100);
    m_quality.store(clamped);
    if (!m_options.controlled && m_kcp) {
        InputEvent event;
        event.type = InputEventType::VideoConfig;
        event.x = clamped;
        event.y = m_fps.load();
        sendInput(event);
    }
}

void RemoteSession::setFps(int fps) {
    const int clamped = std::clamp(fps, 1, 120);
    m_fps.store(clamped);
    if (!m_options.controlled && m_kcp) {
        InputEvent event;
        event.type = InputEventType::VideoConfig;
        event.x = m_quality.load();
        event.y = clamped;
        sendInput(event);
    }
}

void RemoteSession::selectMonitor(int index) {
    m_selectedMonitor.store(index);
    if (!m_options.controlled && m_kcp) {
        InputEvent event;
        event.type = InputEventType::MonitorSelect;
        event.data = index;
        sendInput(event);
    }
}

void RemoteSession::sendInput(const InputEvent& event) {
    if (!m_active.load() || !m_kcp) {
        return;
    }
    const auto bytes = encodeInputEvent(event);
    m_kcp->send(bytes);
}

void RemoteSession::sendEnvelope(
    common::MediaPacketKind kind, std::span<const std::uint8_t> payload) {
    if (m_options.udp == nullptr || !m_target.valid()) {
        return;
    }
    const auto envelope = common::encodeMediaEnvelope(m_options.relayToken, kind);
    std::vector<std::uint8_t> packet;
    packet.reserve(envelope.size() + payload.size());
    packet.insert(packet.end(), envelope.begin(), envelope.end());
    packet.insert(packet.end(), payload.begin(), payload.end());
    const auto sendToEndpoint = [&](const common::UdpEndpoint& endpoint) {
        const auto sent = m_options.udp->sendTo(endpoint, packet);
        if (!sent) {
            spdlog::debug("media send failed to {}:{}: {}", endpoint.ip,
                          endpoint.port, sent.error());
        }
    };
    // KCP 只走中继，避免同一 conv 在两条路径上产生重复/乱序。
    if (kind == common::MediaPacketKind::Kcp) {
        sendToEndpoint(m_relayTarget);
    } else {
        sendToEndpoint(m_target);
        if (m_dualPath && !(m_relayTarget == m_target)) {
            sendToEndpoint(m_relayTarget);
        }
    }
}

void RemoteSession::sendVideoFrame(
    std::vector<std::uint8_t> accessUnit, bool keyframe, std::uint64_t timestampUs) {
    if (accessUnit.empty()) {
        return;
    }
    const std::size_t chunkSize = common::kMaxVideoChunkBytes;
    const std::size_t packetCount = (accessUnit.size() + chunkSize - 1) / chunkSize;
    if (packetCount == 0 || packetCount > 65535) {
        return;
    }

    const std::uint32_t frameId = m_nextFrameId++;
    const std::uint8_t quality =
        static_cast<std::uint8_t>(std::clamp(m_quality.load(), 1, 100));
    int parityCount = 0;
    if (m_options.enableFec && packetCount >= 3) {
        parityCount = keyframe
            ? static_cast<int>((packetCount + 3) / 4)
            : static_cast<int>((packetCount + 9) / 10);
        parityCount = std::clamp(parityCount, 1, 32);
        parityCount = std::min(parityCount, static_cast<int>(packetCount) - 1);
    }
    std::vector<std::vector<std::uint8_t>> chunks(packetCount);
    for (std::size_t index = 0; index < packetCount; ++index) {
        const std::size_t offset = index * chunkSize;
        const std::size_t length = std::min(chunkSize, accessUnit.size() - offset);
        chunks[index].assign(accessUnit.begin() + static_cast<std::ptrdiff_t>(offset),
                             accessUnit.begin() + static_cast<std::ptrdiff_t>(offset + length));
    }

    {
        const std::scoped_lock lock(m_assemblyMutex);
        m_sendCache[frameId] = chunks;
        m_sendCacheOrder.push_back(frameId);
        while (m_sendCacheOrder.size() > 4) {
            m_sendCache.erase(m_sendCacheOrder.front());
            m_sendCacheOrder.pop_front();
        }
    }

    for (std::size_t index = 0; index < chunks.size(); ++index) {
        common::VideoHeader header;
        header.flags = (index == 0 && keyframe) ? common::kVideoFlagKeyFrame : 0;
        if (index + 1 == chunks.size()) {
            header.flags = static_cast<std::uint8_t>(
                header.flags | common::kVideoFlagLastFragment);
        }
        header.frameId = frameId;
        header.packetIndex = static_cast<std::uint16_t>(index);
        header.packetCount = static_cast<std::uint16_t>(chunks.size());
        header.quality = quality;
        header.sendTimestampUs = timestampUs;
        const auto headerBytes = common::encodeVideoHeader(header);

        std::vector<std::uint8_t> payload;
        payload.reserve(headerBytes.size() + chunks[index].size());
        payload.insert(payload.end(), headerBytes.begin(), headerBytes.end());
        payload.insert(payload.end(), chunks[index].begin(), chunks[index].end());
        sendEnvelope(common::MediaPacketKind::Video, payload);
    }

    for (int parityIndex = 0; parityIndex < parityCount; ++parityIndex) {
        std::size_t maximumLength = 0;
        for (std::size_t index = static_cast<std::size_t>(parityIndex);
             index < chunks.size();
             index += static_cast<std::size_t>(parityCount)) {
            maximumLength = std::max(maximumLength, chunks[index].size());
        }
        std::vector<std::uint8_t> parity(common::kFecHeaderBytes + maximumLength, 0);
        writeU32(parity.data(), static_cast<std::uint32_t>(maximumLength));
        for (std::size_t index = static_cast<std::size_t>(parityIndex);
             index < chunks.size();
             index += static_cast<std::size_t>(parityCount)) {
            const auto& chunk = chunks[index];
            for (std::size_t byte = 0; byte < chunk.size(); ++byte) {
                parity[common::kFecHeaderBytes + byte] ^= chunk[byte];
            }
        }

        common::VideoHeader header;
        header.flags = common::kVideoFlagFec;
        header.frameId = frameId;
        header.packetIndex = static_cast<std::uint16_t>(parityIndex);
        header.packetCount = static_cast<std::uint16_t>(chunks.size());
        header.quality = quality;
        header.reserved[0] = static_cast<std::uint8_t>(parityCount);
        header.sendTimestampUs = timestampUs;
        const auto headerBytes = common::encodeVideoHeader(header);

        std::vector<std::uint8_t> payload;
        payload.reserve(headerBytes.size() + parity.size());
        payload.insert(payload.end(), headerBytes.begin(), headerBytes.end());
        payload.insert(payload.end(), parity.begin(), parity.end());
        sendEnvelope(common::MediaPacketKind::Video, payload);
    }

    m_framesInWindow.fetch_add(1);
    m_bytesInWindow.fetch_add(accessUnit.size());
    m_packetsInWindow.fetch_add(chunks.size() + static_cast<std::size_t>(parityCount));
    {
        const std::scoped_lock lock(m_statsMutex);
        m_stats.width = m_capture ? m_capture->width() : m_stats.width;
        m_stats.height = m_capture ? m_capture->height() : m_stats.height;
    }
}

void RemoteSession::receiveLoop() {
    spdlog::info("session {} receive loop entered", m_options.sessionId);
    m_decoder = std::make_unique<H264Decoder>();
    auto lastProbe = std::chrono::steady_clock::now();
    if (m_options.controlled) {
        m_injector = std::make_unique<InputInjector>();
        m_injector->setMonitor(m_selectedMonitor.load());
    }

    while (!m_stopping.load()) {
        common::UdpEndpoint sender;
        auto received = m_options.udp->receive(sender, 20);
        if (received) {
            handleDatagram(sender, received.value());
        }
        if (m_kcp) {
            m_kcp->update();
        }
        drainKcpMessages();
        serviceAssemblies();
        if (!m_options.controlled && m_waitingForKeyframe) {
            const auto now = std::chrono::steady_clock::now();
            if (now - m_lastKeyframeRequest > std::chrono::milliseconds(150)) {
                requestKeyframe("wait_idr");
            }
        }

        const auto now = std::chrono::steady_clock::now();
        if (now - lastProbe >= std::chrono::seconds(1)) {
            sendProbe();
            lastProbe = now;
        }
        if (!m_options.controlled && m_kcp) {
            static thread_local auto lastReport = std::chrono::steady_clock::now();
            if (now - lastReport >= std::chrono::milliseconds(200)) {
                lastReport = now;
                const std::uint32_t seen = m_packetsSeen.exchange(0);
                const std::uint32_t missing = m_missingPackets.exchange(0);
                const int loss = (seen + missing) == 0
                                     ? 0
                                     : static_cast<int>(missing * 1000ull /
                                                        (seen + missing));
                InputEvent report;
                report.type = InputEventType::ReceiverReport;
                report.x = loss;
                report.y = m_rttMs.load();
                m_kcp->send(encodeInputEvent(report));
                const std::scoped_lock lock(m_statsMutex);
                m_stats.lossPermille = loss;
                m_stats.rttMs = m_rttMs.load();
                m_stats.targetBitrateKbps = m_targetBitrateKbps.load();
            }
        }
        const auto elapsed = std::chrono::duration<double>(now - m_statsWindowStart).count();
        if (elapsed >= 1.0) {
            spdlog::debug("session {} loop tick fps={} bytes={}", m_options.sessionId,
                         m_framesInWindow.load(), m_bytesInWindow.load());
            const auto frames = m_framesInWindow.exchange(0);
            const auto bytes = m_bytesInWindow.exchange(0);
            const auto nacks = m_nacksInWindow.exchange(0);
            const auto packets = m_packetsInWindow.exchange(0);
            std::scoped_lock lock(m_statsMutex);
            m_stats.fps = static_cast<float>(frames / elapsed);
            m_stats.megabitsPerSecond =
                static_cast<float>((bytes * 8.0) / (elapsed * 1000000.0));
            m_stats.lossPercent = static_cast<float>(
                packets == 0 ? 0.0 : (nacks * 100.0 / packets));
            m_statsWindowStart = now;
            spdlog::debug("session {} stats: fps={:.1f} mbps={:.2f} loss={:.1f}%", m_options.sessionId, m_stats.fps, m_stats.megabitsPerSecond, m_stats.lossPercent);
        }
    }
    m_injector.reset();
    m_decoder.reset();
}

void RemoteSession::drainKcpMessages() {
    if (!m_kcp) {
        return;
    }
    std::vector<std::uint8_t> message;
    while (m_kcp->receive(message)) {
        InputEvent event;
        if (!decodeInputEvent(message, event)) {
            continue;
        }
        if (event.type == InputEventType::ReceiverReport) {
            if (m_options.controlled) {
                m_cc.setCap(m_qualityCapKbps.load());
                m_cc.onReport(event.x, event.y);
                m_targetBitrateKbps.store(m_cc.targetKbps());
                m_congestionFpsScale.store(m_cc.fpsScale());
                const std::scoped_lock lock(m_statsMutex);
                m_stats.targetBitrateKbps = m_targetBitrateKbps.load();
                m_stats.lossPermille = event.x;
                m_stats.rttMs = event.y;
            }
            continue;
        }
        if (event.type == InputEventType::MonitorSelect) {
            m_selectedMonitor.store(event.data);
            if (m_injector) {
                m_injector->setMonitor(event.data);
            }
            continue;
        }
        if (event.type == InputEventType::VideoConfig) {
            m_quality.store(std::clamp(event.x, 1, 100));
            m_fps.store(std::clamp(event.y, 1, 120));
            continue;
        }
        if (m_options.controlled && m_injector) {
            m_injector->apply(event);
        }
    }
}

void RemoteSession::handleDatagram(
    const common::UdpEndpoint& /*sender*/, std::span<const std::uint8_t> bytes) {
    const auto envelope = common::decodeMediaEnvelope(bytes);
    if (!envelope || envelope.value().token != m_options.relayToken) {
        return;
    }
    const auto payload = bytes.subspan(common::kMediaEnvelopeSize);
    switch (envelope.value().kind) {
        case common::MediaPacketKind::Video:
            if (!m_options.controlled) {
                handleVideo(payload);
            }
            break;
        case common::MediaPacketKind::Kcp:
            handleKcp(payload);
            break;
        case common::MediaPacketKind::Nack:
            if (m_options.controlled) {
                handleNack(payload);
            }
            break;
        case common::MediaPacketKind::Control:
            if (payload.empty()) {
                break;
            }
            if (payload[0] == 1) {
                // 主控端请求 IDR。
                if (m_options.controlled) {
                    m_forceKeyframe.store(true);
                }
            } else if (payload[0] == 2 && payload.size() >= 5) {
                // 被控端上报编码器真实尺寸（已按 16 对齐）。
                const int width = payload[1] | (payload[2] << 8);
                const int height = payload[3] | (payload[4] << 8);
                if (width > 0 && height > 0) {
                    m_visibleWidth = width;
                    m_visibleHeight = height;
                }
            }
            break;
        case common::MediaPacketKind::Probe:
            if (payload.size() >= 8) {
                spdlog::debug("probe rx -> ack");
                sendEnvelope(common::MediaPacketKind::ProbeAck, payload);
            }
            break;
        case common::MediaPacketKind::ProbeAck:
            if (payload.size() >= 8) {
                std::uint64_t stamp = 0;
                for (int index = 0; index < 8; ++index) {
                    stamp |= static_cast<std::uint64_t>(payload[index]) << (index * 8);
                }
                const std::uint64_t now = nowMicroseconds();
                if (now >= stamp) {
                    const auto rtt = static_cast<int>((now - stamp) / 1000);
                    m_rttMs.store(std::min(rtt, 60000));
                    spdlog::debug("probe ack rtt={} ms", rtt);
                }
            }
            break;
    }
}

void RemoteSession::recoverAssembly(FrameAssembly& assembly) {
    if (assembly.parityCount == 0 ||
        assembly.received >= assembly.packetCount) {
        return;
    }
    const std::uint16_t parityCount = assembly.parityCount;
    for (std::uint16_t group = 0;
         group < parityCount && assembly.received < assembly.packetCount;
         ++group) {
        const auto& parity = assembly.parity[group];
        if (parity.size() < common::kFecHeaderBytes) {
            continue;
        }
        const std::uint32_t maximumLength = readU32(parity.data());
        if (maximumLength > common::kMaxVideoChunkBytes) {
            continue;
        }
        int missingIndex = -1;
        int missingCount = 0;
        for (std::uint32_t index = group; index < assembly.packetCount;
             index += parityCount) {
            if (assembly.packets[index].empty()) {
                missingIndex = static_cast<int>(index);
                if (++missingCount > 1) {
                    break;
                }
            }
        }
        if (missingCount != 1) {
            continue;
        }
        std::vector<std::uint8_t> recovered(maximumLength, 0);
        for (std::uint32_t byte = 0; byte < maximumLength; ++byte) {
            const std::size_t offset = common::kFecHeaderBytes + byte;
            recovered[byte] = offset < parity.size() ? parity[offset] : 0;
        }
        for (std::uint32_t index = group; index < assembly.packetCount;
             index += parityCount) {
            if (static_cast<int>(index) == missingIndex) {
                continue;
            }
            const auto& chunk = assembly.packets[index];
            const std::size_t bytes = std::min<std::size_t>(chunk.size(), maximumLength);
            for (std::size_t byte = 0; byte < bytes; ++byte) {
                recovered[byte] ^= chunk[byte];
            }
        }
        assembly.packets[static_cast<std::size_t>(missingIndex)] =
            std::move(recovered);
        ++assembly.received;
        m_fecRecovered.fetch_add(1);
    }
}

void RemoteSession::handleVideo(std::span<const std::uint8_t> bytes) {
    const auto decoded = common::decodeVideoHeader(bytes);
    if (!decoded) {
        return;
    }
    const auto& header = decoded.value();
    if (bytes.size() <= common::kVideoHeaderSize) {
        return;
    }
    if (m_lastDeliveredFrameId != 0 && header.frameId <= m_lastDeliveredFrameId) {
        return;  // 已经交付过的旧帧/迟到冗余包
    }
    const auto data = bytes.subspan(common::kVideoHeaderSize);

    m_packetsSeen.fetch_add(1);
    const bool keyframe = (header.flags & common::kVideoFlagKeyFrame) != 0;
    const bool fec = (header.flags & common::kVideoFlagFec) != 0;
    std::vector<std::uint8_t> completedJpeg;
    std::uint64_t timestamp = 0;
    bool completedKeyframe = false;
    {
        const std::scoped_lock lock(m_assemblyMutex);
        auto& assembly = m_assemblies[header.frameId];
        if (assembly.packetCount == 0) {
            assembly.packetCount = header.packetCount;
            assembly.packets.resize(header.packetCount);
            assembly.createdAt = std::chrono::steady_clock::now();
            assembly.keyframe = keyframe;
        }
        if (header.packetCount != assembly.packetCount) {
            return;
        }
        assembly.lastPacketAt = std::chrono::steady_clock::now();
        if (fec) {
            const int parityCount = header.reserved[0];
            if (parityCount <= 0 ||
                parityCount >= static_cast<int>(assembly.packetCount)) {
                return;
            }
            if (assembly.parityCount == 0) {
                assembly.parityCount = static_cast<std::uint16_t>(parityCount);
                assembly.parity.resize(assembly.parityCount);
            }
            if (assembly.parityCount != parityCount ||
                header.packetIndex >= assembly.parityCount) {
                return;
            }
            if (assembly.parity[header.packetIndex].empty()) {
                assembly.parity[header.packetIndex].assign(data.begin(), data.end());
            }
            recoverAssembly(assembly);
        } else {
            if (header.packetIndex >= assembly.packets.size()) {
                return;
            }
            if (assembly.packets[header.packetIndex].empty()) {
                assembly.packets[header.packetIndex].assign(data.begin(), data.end());
                ++assembly.received;
            }
            recoverAssembly(assembly);
        }
        if (assembly.received == assembly.packetCount) {
            std::size_t total = 0;
            for (const auto& chunk : assembly.packets) {
                total += chunk.size();
            }
            completedJpeg.reserve(total);
            for (const auto& chunk : assembly.packets) {
                completedJpeg.insert(completedJpeg.end(), chunk.begin(), chunk.end());
            }
            timestamp = header.sendTimestampUs;
            completedKeyframe = assembly.keyframe;
            m_assemblies.erase(header.frameId);
        }
    }

    if (!completedJpeg.empty()) {
        deliverFrame(std::move(completedJpeg), timestamp, header.frameId,
                     completedKeyframe);
    }
}

void RemoteSession::handleKcp(std::span<const std::uint8_t> bytes) {
    if (m_kcp) {
        m_kcp->input(bytes);
    }
}

void RemoteSession::handleNack(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 6) {
        return;
    }
    const std::uint32_t frameId = readU32(bytes.data());
    std::vector<std::uint16_t> indices;
    for (std::size_t offset = 4; offset + 2 <= bytes.size(); offset += 2) {
        indices.push_back(readU16(bytes.data() + offset));
    }
    resendFrame(frameId, indices);
    if (m_options.controlled) {
        m_cc.onNackBurst(static_cast<int>(indices.size()));
        m_targetBitrateKbps.store(m_cc.targetKbps());
    }
}

void RemoteSession::resendFrame(
    std::uint32_t frameId, const std::vector<std::uint16_t>& indices) {
    std::vector<std::vector<std::uint8_t>> chunks;
    {
        const std::scoped_lock lock(m_assemblyMutex);
        const auto iterator = m_sendCache.find(frameId);
        if (iterator == m_sendCache.end()) {
            return;
        }
        chunks = iterator->second;
    }

    for (const auto index : indices) {
        if (index >= chunks.size()) {
            continue;
        }
        common::VideoHeader header;
        header.flags = common::kVideoFlagRetransmit;
        if (index == 0) {
            header.flags = static_cast<std::uint8_t>(
                header.flags | common::kVideoFlagKeyFrame);
        }
        header.frameId = frameId;
        header.packetIndex = index;
        header.packetCount = static_cast<std::uint16_t>(chunks.size());
        header.quality = static_cast<std::uint8_t>(std::clamp(m_quality.load(), 1, 100));
        header.sendTimestampUs = nowMicroseconds();
        const auto headerBytes = common::encodeVideoHeader(header);
        std::vector<std::uint8_t> payload;
        payload.reserve(headerBytes.size() + chunks[index].size());
        payload.insert(payload.end(), headerBytes.begin(), headerBytes.end());
        payload.insert(payload.end(), chunks[index].begin(), chunks[index].end());
        sendEnvelope(common::MediaPacketKind::Video, payload);
    }
}

void RemoteSession::serviceAssemblies() {
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::pair<std::uint32_t, std::vector<std::uint16_t>>> nacks;
    {
        const std::scoped_lock lock(m_assemblyMutex);
        for (auto iterator = m_assemblies.begin(); iterator != m_assemblies.end();) {
            auto& assembly = iterator->second;
            const auto age = now - assembly.createdAt;
            if (age > std::chrono::milliseconds(60)) {
                if (assembly.received > 0 && !m_options.controlled) {
                    requestKeyframe("assembly_timeout");
                }
                iterator = m_assemblies.erase(iterator);
                continue;
            }
            if (assembly.received < assembly.packetCount &&
                assembly.nackCount < 3 &&
                now - assembly.lastPacketAt > std::chrono::milliseconds(10)) {
                std::vector<std::uint16_t> missing;
                for (std::uint16_t index = 0;
                     index < assembly.packetCount && missing.size() < 128; ++index) {
                    if (assembly.packets[index].empty()) {
                        missing.push_back(index);
                    }
                }
                if (!missing.empty()) {
                    if (assembly.nackCount == 0) {
                        // 只按“帧内第一次缺片”统计丢包，避免多轮 NACK 重复计数。
                        m_missingPackets.fetch_add(
                            static_cast<std::uint32_t>(missing.size()));
                    }
                    ++assembly.nackCount;
                    ++m_nacksInWindow;
                    nacks.emplace_back(iterator->first, std::move(missing));
                }
            }
            ++iterator;
        }
    }

    for (const auto& [frameId, missing] : nacks) {
        std::vector<std::uint8_t> payload(4 + missing.size() * 2);
        writeU32(payload.data(), frameId);
        for (std::size_t index = 0; index < missing.size(); ++index) {
            writeU16(payload.data() + 4 + index * 2, missing[index]);
        }
        // NACK 本身也会丢，发两份提高到达率。
        sendEnvelope(common::MediaPacketKind::Nack, payload);
        sendEnvelope(common::MediaPacketKind::Nack, payload);
    }
}

void RemoteSession::resetDecoderState() {
    m_waitingForKeyframe = true;
    m_lastDeliveredFrameId = 0;
    m_keyframeRequestCount = 0;
    m_lastKeyframeRequest = {};
    m_forceKeyframe.store(true);
}

void RemoteSession::requestKeyframe(const char* reason) {
    if (m_options.controlled) {
        return;  // 只有接收方发请求
    }
    if (m_keyframeRequestCount >= 20) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (m_lastKeyframeRequest.time_since_epoch().count() != 0 &&
        now - m_lastKeyframeRequest < std::chrono::milliseconds(40)) {
        return;
    }
    m_lastKeyframeRequest = now;
    ++m_keyframeRequestCount;
    spdlog::debug("IDR request {} (#{})", reason, m_keyframeRequestCount);
    const std::uint8_t payload[2] = {1, 0};
    sendEnvelope(common::MediaPacketKind::Control, payload);
    sendEnvelope(common::MediaPacketKind::Control, payload);
}

void RemoteSession::sendProbe() {
    const std::uint64_t stamp = nowMicroseconds();
    m_lastProbeSentUs.store(stamp);
    std::uint8_t payload[8];
    for (int index = 0; index < 8; ++index) {
        payload[index] = static_cast<std::uint8_t>((stamp >> (index * 8)) & 0xFF);
    }
    sendEnvelope(common::MediaPacketKind::Probe, payload);
}

void RemoteSession::sendVideoInfo(int width, int height) {
    if (width <= 0 || height <= 0) {
        return;
    }
    const std::uint8_t payload[5] = {
        2,
        static_cast<std::uint8_t>(width & 0xFF),
        static_cast<std::uint8_t>((width >> 8) & 0xFF),
        static_cast<std::uint8_t>(height & 0xFF),
        static_cast<std::uint8_t>((height >> 8) & 0xFF)};
    sendEnvelope(common::MediaPacketKind::Control, payload);
}

void RemoteSession::deliverFrame(
    std::vector<std::uint8_t> accessUnit, std::uint64_t sendTimestampUs,
    std::uint32_t frameId, bool keyframe) {
    if (!m_decoder) {
        return;
    }
    // H.264 有帧间依赖：等 IDR 期间丢弃所有 P 帧；IDR 到达后重新对齐。
    if (m_waitingForKeyframe && !keyframe) {
        return;
    }
    if (!m_waitingForKeyframe && m_lastDeliveredFrameId != 0 &&
        frameId != m_lastDeliveredFrameId + 1 && !keyframe) {
        m_waitingForKeyframe = true;
        requestKeyframe("gap");
        return;
    }

    bool produced = false;
    auto decoded = m_decoder->decode(accessUnit.data(), accessUnit.size(), produced);
    if (!decoded) {
        m_waitingForKeyframe = true;
        requestKeyframe("decode_failed");
        spdlog::debug("H.264 decode failed: {}", decoded.error());
        return;
    }
    if (!produced) {
        return;
    }
    if (keyframe) {
        const bool recovered = m_waitingForKeyframe && m_keyframesReceived > 0;
        m_waitingForKeyframe = false;
        m_keyframeRequestCount = 0;
        if (recovered) {
            ++m_recoveries;
        }
        ++m_keyframesReceived;
    }
    m_lastDeliveredFrameId = frameId;

    if (m_visibleWidth > 0 && m_visibleHeight > 0 &&
        (decoded.value().width != m_visibleWidth ||
         decoded.value().height != m_visibleHeight)) {
        const int cropWidth = std::min(decoded.value().width, m_visibleWidth);
        const int cropHeight = std::min(decoded.value().height, m_visibleHeight);
        if (cropWidth > 0 && cropHeight > 0) {
            DecodedImage cropped;
            cropped.width = cropWidth;
            cropped.height = cropHeight;
            cropped.bgra.resize(static_cast<std::size_t>(cropWidth) * cropHeight * 4);
            for (int row = 0; row < cropHeight; ++row) {
                std::memcpy(
                    cropped.bgra.data() + static_cast<std::size_t>(row) * cropWidth * 4,
                    decoded.value().bgra.data() +
                        static_cast<std::size_t>(row) * decoded.value().width * 4,
                    static_cast<std::size_t>(cropWidth) * 4);
            }
            decoded.value() = std::move(cropped);
        }
    }

    const int frameWidth = decoded.value().width;
    const int frameHeight = decoded.value().height;
    {
        const std::scoped_lock lock(m_frameMutex);
        m_latestFrame = std::move(decoded.value());
        ++m_frameSequence;
    }
    m_framesInWindow.fetch_add(1);
    m_bytesInWindow.fetch_add(accessUnit.size());

    const float latency = static_cast<float>(
        std::max<std::uint64_t>(0, nowMicroseconds() - sendTimestampUs) / 1000.0);
    {
        const std::scoped_lock lock(m_statsMutex);
        m_stats.width = frameWidth;
        m_stats.height = frameHeight;
        m_stats.keyframes = m_keyframesReceived;
        m_stats.recoveries = m_recoveries;
        m_stats.fecRecovered = m_fecRecovered.load();
        m_stats.packetsReceived = static_cast<int>(m_packetsSeen.load());
        m_stats.targetBitrateKbps = m_targetBitrateKbps.load();
        m_stats.rttMs = m_rttMs.load();
        m_stats.packetsReceived = static_cast<int>(m_packetsSeen.load());
        if (latency > 0.0f && latency < 5000.0f) {
            m_stats.latencyMs = m_stats.latencyMs == 0.0f
                                    ? latency
                                    : m_stats.latencyMs * 0.85f + latency * 0.15f;
        }
    }
}

void RemoteSession::updateStats(
    float latencyMs, std::uint16_t /*quality*/, bool /*lost*/) {
    const std::scoped_lock lock(m_statsMutex);
    if (latencyMs > 0.0f) {
        m_stats.latencyMs = latencyMs;
    }
}

void RemoteSession::captureLoop() {
    m_encoder = createVideoEncoder();
    if (!m_encoder) {
        spdlog::error("no usable H.264 encoder (MF or OpenH264)");
        {
            const std::scoped_lock lock(m_statusMutex);
            m_status = "无可用 H.264 编码器（缺少 OpenH264 DLL）";
        }
        if (m_statusCallback) {
            m_statusCallback(status());
        }
        return;
    }
    m_capture = std::make_unique<DesktopDuplicator>();

    int currentMonitor = m_selectedMonitor.load();
    auto initialized = m_capture->initialize(currentMonitor);
    while (!initialized && !m_stopping.load()) {
        spdlog::warn("capture initialize failed: {}", initialized.error());
        std::this_thread::sleep_for(std::chrono::seconds(1));
        currentMonitor = m_selectedMonitor.load();
        initialized = m_capture->initialize(currentMonitor);
    }
    if (!initialized) {
        return;
    }

    {
        const std::scoped_lock lock(m_statsMutex);
        m_stats.width = m_capture->width();
        m_stats.height = m_capture->height();
    }

    int appliedFps = m_fps.load();
    m_appliedQuality = m_quality.load();
    const int initialBitrate = bitrateForQuality(
        m_appliedQuality, m_capture->width(), m_capture->height(),
        m_options.maxBitrateKbps);
    m_qualityCapKbps.store(initialBitrate);
    m_targetBitrateKbps.store(initialBitrate);
    int appliedBitrate = initialBitrate;
    const auto encoderReady = m_encoder->configure(
        m_capture->width(), m_capture->height(), appliedFps, initialBitrate);
    if (!encoderReady) {
        spdlog::error("H.264 encoder configure failed: {}", encoderReady.error());
        return;
    }
    sendVideoInfo(m_capture->width(), m_capture->height());
    sendVideoInfo(m_capture->width(), m_capture->height());

    auto nextFrame = std::chrono::steady_clock::now();
    CapturedFrame frame;
    while (!m_stopping.load()) {
        if (currentMonitor != m_selectedMonitor.load()) {
            currentMonitor = m_selectedMonitor.load();
            m_capture->reset();
            const auto switched = m_capture->initialize(currentMonitor);
            if (switched) {
                sendVideoInfo(m_capture->width(), m_capture->height());
            }
            if (!switched) {
                spdlog::warn("monitor switch failed: {}", switched.error());
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }
        }

        auto captured = m_capture->capture(frame, 100);
        static bool firstCaptureLogged = false;
        if (!captured) {
            if (captured.error() == "access_lost") {
                spdlog::warn("desktop duplication access lost; reinitializing");
                m_capture->reset();
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                const auto reinitialized = m_capture->initialize(currentMonitor);
                if (!reinitialized) {
                    spdlog::warn("capture reinitialize failed: {}", reinitialized.error());
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                }
            } else if (captured.error() != "timeout") {
                spdlog::warn("capture failed: {}", captured.error());
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
            continue;
        }

        if (!firstCaptureLogged) {
            firstCaptureLogged = true;
            spdlog::info("session {} first captured frame {}x{}", m_options.sessionId,
                         frame.width, frame.height);
        }
        const int fpsNow = std::max(1, m_fps.load());
        if (fpsNow != appliedFps) {
            appliedFps = fpsNow;
            const auto reconfigured = m_encoder->configure(
                frame.width, frame.height, appliedFps, appliedBitrate);
            if (!reconfigured) {
                spdlog::warn("encoder fps change failed: {}", reconfigured.error());
            }
        }
        if (m_quality.load() != m_appliedQuality) {
            m_appliedQuality = m_quality.load();
            const int cap = bitrateForQuality(m_appliedQuality, frame.width,
                                              frame.height,
                                              m_options.maxBitrateKbps);
            m_qualityCapKbps.store(cap);
            m_targetBitrateKbps.store(cap);
        }
        // 拥塞控制只写目标码率，真正下发编码器在这里做，避免跨线程碰 MFT。
        const int target = std::min(m_targetBitrateKbps.load(),
                                    m_qualityCapKbps.load());
        if (target != appliedBitrate) {
            appliedBitrate = target;
            m_encoder->setBitrate(target);
        }

        const bool forceKeyframe = m_forceKeyframe.exchange(false);
        if (forceKeyframe) {
            // 关键帧请求可能伴随尺寸信息丢失，这里补发一次真实尺寸。
            sendVideoInfo(frame.width, frame.height);
        }
        const auto encodeStart = std::chrono::steady_clock::now();
        auto encoded = m_encoder->encode(
            frame.bgra.data(), frame.width, frame.height, frame.width * 4,
            forceKeyframe);
        const auto encodeEnd = std::chrono::steady_clock::now();
        if (!encoded) {
            spdlog::warn("H.264 encode failed: {}", encoded.error());
            continue;
        }
        if (!encoded.value().bytes.empty()) {
            const std::size_t accessUnitBytes = encoded.value().bytes.size();
            const bool isKeyframe = encoded.value().keyframe;
            sendVideoFrame(std::move(encoded.value().bytes), isKeyframe,
                           nowMicroseconds());
            spdlog::trace("capture {}x{} encode {} ms, {} bytes key={}",
                          frame.width, frame.height,
                          std::chrono::duration_cast<std::chrono::milliseconds>(
                              encodeEnd - encodeStart)
                              .count(),
                          accessUnitBytes, isKeyframe);
        }

        const int scale = std::clamp(m_congestionFpsScale.load(), 25, 100);
        const int fps = std::max(5, m_fps.load() * scale / 100);
        nextFrame += std::chrono::milliseconds(1000 / fps);
        const auto now = std::chrono::steady_clock::now();
        if (nextFrame > now) {
            std::this_thread::sleep_until(nextFrame);
        } else {
            nextFrame = now;
        }
    }

    m_capture->reset();
    m_capture.reset();
    m_encoder.reset();
}

}  // namespace ra::client
