#include "session/RemoteSession.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <exception>
#include <span>
#include <utility>

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include "capture/DesktopDuplicator.h"
#include "codec/JpegCodec.h"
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
    std::vector<std::uint8_t> jpeg, std::uint64_t timestampUs) {
    if (jpeg.empty()) {
        return;
    }
    const std::size_t chunkSize = common::kMaxVideoPayloadBytes;
    const std::size_t packetCount = (jpeg.size() + chunkSize - 1) / chunkSize;
    if (packetCount == 0 || packetCount > 65535) {
        return;
    }

    const std::uint32_t frameId = m_nextFrameId++;
    const std::uint8_t quality =
        static_cast<std::uint8_t>(std::clamp(m_quality.load(), 1, 100));
    std::vector<std::vector<std::uint8_t>> chunks(packetCount);
    for (std::size_t index = 0; index < packetCount; ++index) {
        const std::size_t offset = index * chunkSize;
        const std::size_t length = std::min(chunkSize, jpeg.size() - offset);
        chunks[index].assign(jpeg.begin() + static_cast<std::ptrdiff_t>(offset),
                             jpeg.begin() + static_cast<std::ptrdiff_t>(offset + length));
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
        header.flags = index == 0 ? common::kVideoFlagKeyFrame : 0;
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

    m_framesInWindow.fetch_add(1);
    m_bytesInWindow.fetch_add(jpeg.size());
    m_packetsInWindow.fetch_add(chunks.size());
    {
        const std::scoped_lock lock(m_statsMutex);
        m_stats.width = m_capture ? m_capture->width() : m_stats.width;
        m_stats.height = m_capture ? m_capture->height() : m_stats.height;
    }
}

void RemoteSession::receiveLoop() {
    spdlog::info("session {} receive loop entered", m_options.sessionId);
    m_decoder = std::make_unique<WicJpegDecoder>();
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

        const auto now = std::chrono::steady_clock::now();
        if (now - lastProbe >= std::chrono::seconds(1)) {
            sendEnvelope(common::MediaPacketKind::Probe, {});
            lastProbe = now;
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
        case common::MediaPacketKind::Probe:
        case common::MediaPacketKind::ProbeAck:
        case common::MediaPacketKind::Control:
            break;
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
    const auto data = bytes.subspan(common::kVideoHeaderSize);

    std::vector<std::uint8_t> completedJpeg;
    std::uint64_t timestamp = 0;
    {
        const std::scoped_lock lock(m_assemblyMutex);
        auto& assembly = m_assemblies[header.frameId];
        if (assembly.packetCount == 0) {
            assembly.packetCount = header.packetCount;
            assembly.packets.resize(header.packetCount);
            assembly.createdAt = std::chrono::steady_clock::now();
        }
        if (header.packetCount != assembly.packetCount ||
            header.packetIndex >= assembly.packets.size()) {
            return;
        }
        assembly.lastPacketAt = std::chrono::steady_clock::now();
        if (assembly.packets[header.packetIndex].empty()) {
            assembly.packets[header.packetIndex].assign(data.begin(), data.end());
            ++assembly.received;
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
            m_assemblies.erase(header.frameId);
        }
    }

    if (!completedJpeg.empty()) {
        deliverFrame(std::move(completedJpeg), timestamp);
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
            if (age > std::chrono::milliseconds(100)) {
                iterator = m_assemblies.erase(iterator);
                continue;
            }
            if (assembly.received < assembly.packetCount &&
                assembly.nackCount < 2 &&
                now - assembly.lastPacketAt > std::chrono::milliseconds(20)) {
                std::vector<std::uint16_t> missing;
                for (std::uint16_t index = 0;
                     index < assembly.packetCount && missing.size() < 128; ++index) {
                    if (assembly.packets[index].empty()) {
                        missing.push_back(index);
                    }
                }
                if (!missing.empty()) {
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
        sendEnvelope(common::MediaPacketKind::Nack, payload);
    }
}

void RemoteSession::deliverFrame(
    std::vector<std::uint8_t> jpeg, std::uint64_t sendTimestampUs) {
    if (!m_decoder) {
        return;
    }
    auto decoded = m_decoder->decode(jpeg.data(), jpeg.size());
    if (!decoded) {
        spdlog::debug("JPEG decode failed: {}", decoded.error());
        return;
    }

    const int frameWidth = decoded.value().width;
    const int frameHeight = decoded.value().height;
    {
        const std::scoped_lock lock(m_frameMutex);
        m_latestFrame = std::move(decoded.value());
        ++m_frameSequence;
    }
    m_framesInWindow.fetch_add(1);
    m_bytesInWindow.fetch_add(jpeg.size());

    const float latency = static_cast<float>(
        std::max<std::uint64_t>(0, nowMicroseconds() - sendTimestampUs) / 1000.0);
    {
        const std::scoped_lock lock(m_statsMutex);
        m_stats.width = frameWidth;
        m_stats.height = frameHeight;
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
    m_encoder = std::make_unique<WicJpegEncoder>();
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

    auto nextFrame = std::chrono::steady_clock::now();
    CapturedFrame frame;
    while (!m_stopping.load()) {
        if (currentMonitor != m_selectedMonitor.load()) {
            currentMonitor = m_selectedMonitor.load();
            m_capture->reset();
            const auto switched = m_capture->initialize(currentMonitor);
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
        const auto encodeStart = std::chrono::steady_clock::now();
        auto jpeg = m_encoder->encode(
            frame.bgra.data(), frame.width, frame.height, frame.width * 4,
            m_quality.load());
        const auto encodeEnd = std::chrono::steady_clock::now();
        if (!jpeg) {
            spdlog::warn("JPEG encode failed: {}", jpeg.error());
            continue;
        }
        const std::size_t jpegBytes = jpeg.value().size();
        sendVideoFrame(std::move(jpeg.value()), nowMicroseconds());
        spdlog::trace("capture {}x{} encode {} ms, jpeg {} bytes", frame.width,
                      frame.height,
                      std::chrono::duration_cast<std::chrono::milliseconds>(
                          encodeEnd - encodeStart)
                          .count(),
                      jpegBytes);

        const int fps = std::max(1, m_fps.load());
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
