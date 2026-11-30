#include "net/KcpChannel.h"

#include <algorithm>
#include <chrono>

extern "C" {
#include "ikcp.h"
}

namespace ra::client {
namespace {

std::uint32_t nowMilliseconds() {
    return static_cast<std::uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

}  // namespace

KcpChannel::KcpChannel(std::uint32_t conversation, OutputCallback output)
    : m_output(std::move(output)) {
    m_kcp = ::ikcp_create(conversation, this);
    if (m_kcp != nullptr) {
        ::ikcp_setoutput(m_kcp, &KcpChannel::outputCallback);
        ::ikcp_nodelay(m_kcp, 1, 10, 2, 1);
        ::ikcp_wndsize(m_kcp, 256, 512);
        ::ikcp_setmtu(m_kcp, 1200);
        m_lastUpdate = nowMilliseconds();
    }
}

KcpChannel::~KcpChannel() {
    const std::scoped_lock lock(m_mutex);
    if (m_kcp != nullptr) {
        ::ikcp_release(m_kcp);
        m_kcp = nullptr;
    }
}

int KcpChannel::outputCallback(
    const char* buffer, int length, IKCPCB* /*kcp*/, void* user) {
    auto* channel = static_cast<KcpChannel*>(user);
    if (channel != nullptr && channel->m_output != nullptr && length > 0) {
        channel->m_output(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(buffer),
            static_cast<std::size_t>(length)));
    }
    return 0;
}

void KcpChannel::input(std::span<const std::uint8_t> bytes) {
    if (bytes.empty()) {
        return;
    }
    const std::scoped_lock lock(m_mutex);
    if (m_kcp != nullptr) {
        ::ikcp_input(
            m_kcp, reinterpret_cast<const char*>(bytes.data()),
            static_cast<long>(bytes.size()));
    }
}

void KcpChannel::send(std::span<const std::uint8_t> bytes) {
    if (bytes.empty() || bytes.size() > 1200) {
        return;
    }
    const std::scoped_lock lock(m_mutex);
    if (m_kcp == nullptr) {
        return;
    }
    ::ikcp_send(
        m_kcp, reinterpret_cast<const char*>(bytes.data()),
        static_cast<int>(bytes.size()));
    ::ikcp_update(m_kcp, nowMilliseconds());
    flushLocked();
}

void KcpChannel::update() {
    const std::scoped_lock lock(m_mutex);
    if (m_kcp == nullptr) {
        return;
    }
    const std::uint32_t now = nowMilliseconds();
    if (now != m_lastUpdate) {
        m_lastUpdate = now;
        ::ikcp_update(m_kcp, now);
    }
}

void KcpChannel::flushLocked() {
    if (m_kcp != nullptr) {
        ::ikcp_flush(m_kcp);
    }
}

bool KcpChannel::receive(std::vector<std::uint8_t>& message) {
    const std::scoped_lock lock(m_mutex);
    if (m_kcp == nullptr) {
        return false;
    }
    const int size = ::ikcp_peeksize(m_kcp);
    if (size <= 0) {
        return false;
    }
    message.resize(static_cast<std::size_t>(size));
    const int received = ::ikcp_recv(
        m_kcp, reinterpret_cast<char*>(message.data()), size);
    if (received <= 0) {
        message.clear();
        return false;
    }
    message.resize(static_cast<std::size_t>(received));
    return true;
}

int KcpChannel::waitSize() const {
    const std::scoped_lock lock(m_mutex);
    return m_kcp != nullptr ? ::ikcp_peeksize(m_kcp) : 0;
}

}  // namespace ra::client
